/*
 * LlmLordController.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "LlmLordController.h"
#include "LlmStateExporter.h"

#include "../../../lib/callback/CCallback.h"
#include "../../../lib/StartInfo.h"
#include "../../../lib/CPlayerState.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/json/JsonNode.h"
#include "../../../lib/logging/CLogger.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/mapObjects/CGTownInstance.h"

#include <chrono>
#include <stdexcept>

VCMI_LIB_NAMESPACE_BEGIN

namespace
{
	constexpr int MIN_CALLS_PER_TURN = 1;
	constexpr int MAX_CALLS_PER_TURN = 2;

	int64_t nowMs()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch()).count();
	}

	// The MCP payload is itself a JSON string nested inside the JSON-RPC
	// envelope. VCMI's JsonWriter does not re-escape some already-escaped
	// sequences, so raw CR/LF/control characters in snapshot strings can make
	// the agent's JSON.parse fail. State strings are display text only; flatten
	// control characters before serializing.
	std::string flattenControlChars(std::string value)
	{
		for (char & c : value)
		{
			const unsigned char u = static_cast<unsigned char>(c);
			if (u < 0x20 || u == 0x7f)
				c = ' ';
		}
		return value;
	}

	void flattenJsonControlChars(JsonNode & node)
	{
		if (node.isString())
		{
			node.String() = flattenControlChars(node.String());
		}
		else if (node.isStruct())
		{
			for (auto & entry : node.Struct())
				flattenJsonControlChars(entry.second);
		}
		else if (node.isVector())
		{
			for (JsonNode & item : node.Vector())
				flattenJsonControlChars(item);
		}
	}
}

LlmLordController::LlmLordController(CCallback * callback, PlayerColor player, const std::string & logBaseDirectory)
	: callback(callback)
	, player(player)
{
	guard = std::make_unique<LlmLordGuard>(callback, player);
	callLogger = std::make_unique<LlmCallLogger>(
		"map-" + std::to_string(static_cast<int>(player.getNum())),
		"player-" + player.toString(),
		logBaseDirectory);
	broadcaster = std::make_unique<LlmIntentBroadcaster>(callback, player, logBaseDirectory);
}

LlmLordController::~LlmLordController() = default;

void LlmLordController::configureFromStartInfo()
{
	if (!callback || !callback->getStartInfo())
		return;

	const auto & options = callback->getStartInfo()->extraOptionsInfo;

	lordActive = options.llmLordEnabled;
	lordMode = options.llmMode;
	lordTier = options.llmTier;
	longTermMemory = options.llmLongTermMemory;
	councilMode = options.llmCouncilMode;
	allianceMode = options.llmAllianceMode;
	lordCouncil = options.llmLordCouncil;
	councilModeDays = options.llmCouncilModeDays;
	lordCouncilDays = options.llmLordCouncilDays;

	// A config that asks for something this build cannot deliver must be an error,
	// not a quiet substitution: running MEDIUM while the player believes STRONG is
	// exactly the kind of silent downgrade that must not happen. The lord is
	// switched off instead of degraded, and the reason is logged at error level.
	// No exception is thrown here: this runs during AI initialization, outside any
	// handler, so throwing would take the AI thread down with it.
	if (lordActive && options.llmTier == ELlmReasoningTier::STRONG)
	{
		logGlobal->error("LlmLord player=%s: STRONG reasoning tier is not available in this build "
			"(the lobby disables it). The AI lord is DISABLED for this player, native AI is NOT used. "
			"Recompile from source or choose another tier.", player.toString());
		lordActive = false;
		lordMode = ELlmLordMode::DISABLED;
		return;
	}

	// Council modes are implemented in the agent as multi-bot meetings. The UI
	// intentionally keeps both switches source-build-only, so enabling them still
	// requires compiling from source.

	// A disabled master switch always wins, whatever the other flags say.
	if (!lordActive)
		lordMode = ELlmLordMode::DISABLED;

	if (lordMode == ELlmLordMode::DISABLED)
		lordActive = false;

	maxCallsPerTurn = std::clamp(options.llmMaxCallsPerTurn, MIN_CALLS_PER_TURN, MAX_CALLS_PER_TURN);
	contextLimit = options.llmContextLimit > 0 ? options.llmContextLimit : 20000;

	// Mode B is active from the first turn; mode A starts latched off.
	activationLatched = (lordMode == ELlmLordMode::IMMEDIATE);

	const auto & stateMap = callback->getStartInfo()->llmLordStates;
	const auto stateIt = stateMap.find(player);
	if (stateIt != stateMap.end())
	{
		mainHeroId = stateIt->second.mainHeroId;
		lastTaskFailures = stateIt->second.lastTaskFailures;
		activationLatched = stateIt->second.activationLatched;
		// A loaded save is a new planning session even when it is loaded at
		// the same turn number. Start the normal two-call budget fresh.
		currentTurn = -1;
		callsThisTurn = 0;
		logGlobal->info("LlmLord player=%s restored save state: mainHero=%d failures=%d latched=%d savedTurn=%d savedCalls=%d (budget reset)",
			player.toString(), mainHeroId, static_cast<int>(lastTaskFailures.size()),
			activationLatched ? 1 : 0, stateIt->second.currentTurn, stateIt->second.callsThisTurn);
	}

	logGlobal->info("LlmLord player=%s enabled=%d mode=%d tier=%d memory=%d maxCalls=%d",
		player.toString(), lordActive ? 1 : 0, static_cast<int>(lordMode), static_cast<int>(lordTier),
		longTermMemory ? 1 : 0, maxCallsPerTurn);
}

bool LlmLordController::isLordActive() const
{
	return lordActive && lordMode != ELlmLordMode::DISABLED && activationLatched;
}

bool LlmLordController::isLongTermMemoryEnabled() const
{
	return longTermMemory;
}

ELlmLordMode LlmLordController::getLordMode() const
{
	return lordMode;
}

ELlmReasoningTier LlmLordController::getLordTier() const
{
	return lordTier;
}

bool LlmLordController::updateActivation()
{
	if (!lordActive || lordMode == ELlmLordMode::DISABLED)
		return false;

	if (activationLatched)
		return true;

	if (!callback)
		return false;

	// Mode A trigger: a human owned hero or town inside our current fog.
	// Everything here goes through fog-filtered accessors, so "visible" really
	// means visible to this player.
	try
	{
		for (const CGObjectInstance * obj : callback->getAllVisitableObjs())
		{
			if (!obj)
				continue;

			const auto owner = obj->tempOwner;
			if (!owner.isValidPlayer() || owner == player)
				continue;

			const PlayerState * ownerState = callback->getPlayerState(owner);
			if (!ownerState || !ownerState->isHuman())
				continue;

			const bool isHumanHero = dynamic_cast<const CGHeroInstance *>(obj) != nullptr;
			const bool isTown = dynamic_cast<const CGTownInstance *>(obj) != nullptr;

			if (isHumanHero || isTown)
			{
				activationLatched = true;
				persistState();
				logGlobal->info("LlmLord player=%s: human presence detected (%s), lord takes over",
					player.toString(), isHumanHero ? "hero" : "town");
				return true;
			}
		}
	}
	catch (const std::exception & e)
	{
		logGlobal->warn("LlmLord activation scan failed: %s", e.what());
	}

	return false;
}

JsonNode LlmLordController::buildCouncilRequest() const
{
	JsonNode council;
	council.Struct();
	council["mode"].Bool() = councilMode;
	council["allianceMode"].Bool() = allianceMode;
	council["lordCouncil"].Bool() = lordCouncil;
	council["modeDays"].Integer() = councilModeDays;
	council["lordCouncilDays"].Integer() = lordCouncilDays;
	return council;
}

JsonNode LlmLordController::buildPlanningRequest(const JsonNode & snapshot, int turn) const
{
	JsonNode request;
	request.Struct();

	request["tool"].String() = "plan_turn";
	request["player"].String() = player.toString();
	request["turn"].Integer() = turn;
	request["reasoningTier"].Integer() = static_cast<int>(lordTier);
	request["longTermMemory"].Bool() = longTermMemory;
	request["maxCallsPerTurn"].Integer() = maxCallsPerTurn;
	request["planningAttempt"].Integer() = callsThisTurn + 1;
	request["contextLimit"].Integer() = contextLimit;
	request["council"] = buildCouncilRequest();
	request["state"] = snapshot;
	flattenJsonControlChars(request);

	return request;
}

LlmLordTurnResult LlmLordController::processAgentReply(const std::string & requestJson,
                                                       const std::string & rawResponse,
                                                       bool transportOk,
                                                       int turn,
                                                       int day,
                                                       int64_t durationMs)
{
	LlmLordTurnResult result;

	if (!transportOk)
	{
		result.error = "agent service unreachable";
		result.fatal = true;
		callLogger->logCall(turn, day, client.getEndpoint(), requestJson, rawResponse, JsonNode(),
			"TRANSPORT_ERROR", rawResponse, durationMs, false);
		return result;
	}

	// The agent answers a tools/call, so the payload of interest sits in
	// result.content[0].text as a JSON string (MCP text content convention).
	std::string payloadText;
	JsonNode parsedPayload;
	try
	{
		JsonNode response(reinterpret_cast<const std::byte *>(rawResponse.data()), rawResponse.size(), "agent-reply");

		if (response["content"].isVector() && !response["content"].Vector().empty())
		{
			const JsonNode & first = response["content"].Vector().front();
			if (first["text"].isString())
				payloadText = first["text"].String();
		}

		if (payloadText.empty())
		{
			result.error = "agent reply has no text content";
			result.fatal = true;
			callLogger->logCall(turn, day, client.getEndpoint(), requestJson, rawResponse, response,
				"REPLY_NO_CONTENT", result.error, durationMs, false);
			return result;
		}

		parsedPayload = JsonNode(reinterpret_cast<const std::byte *>(payloadText.data()), payloadText.size(), "agent-payload");
	}
	catch (const std::exception & e)
	{
		result.error = std::string("failed to parse agent payload: ") + e.what();
		result.fatal = true;
		// The raw text is stored untouched so a parse failure can still be studied.
		callLogger->logCall(turn, day, client.getEndpoint(), requestJson, rawResponse, JsonNode(),
			"REPLY_PARSE_ERROR", result.error, durationMs, false);
		return result;
	}

	if (parsedPayload["error"].isString() && !parsedPayload["error"].String().empty())
	{
		result.error = parsedPayload["error"].String();
		result.validationRejected = parsedPayload["validationRejected"].isBool() && parsedPayload["validationRejected"].Bool();
		result.fatal = parsedPayload["fatal"].isBool() && parsedPayload["fatal"].Bool();
		const std::string errorCode = parsedPayload["errorCode"].isString()
			? parsedPayload["errorCode"].String() : "AGENT_ERROR";
		callLogger->logCall(turn, day, client.getEndpoint(), requestJson, rawResponse, parsedPayload,
			errorCode, result.error, durationMs, false);
		return result;
	}

	// Layer 1: schema. Layer 2: state guard. Layer 3 (engine legality) happens
	// when the task is actually handed to the pathfinder.
	const auto mapSize = callback->getMapSize();
	std::vector<LlmTask> tasks;
	const LlmTaskValidation schemaResult =
		LlmTaskSchema::validateBatch(parsedPayload["tasks"], mapSize.x, mapSize.y, mapSize.z, tasks);

	if (!schemaResult.ok)
	{
		result.error = schemaResult.errorMessage;
		result.validationRejected = true;
		result.fatal = true;
		callLogger->logCall(turn, day, client.getEndpoint(), requestJson, rawResponse, parsedPayload,
			schemaResult.errorCode, schemaResult.errorMessage, durationMs, false);
		return result;
	}

	std::vector<LlmTask> accepted;
	for (const LlmTask & task : tasks)
	{
		const LlmTaskValidation guardResult = guard->validateTask(task);
		if (!guardResult.ok)
		{
			// Reject the whole batch on the first illegal intent: the agent is
			// expected to replan as a coherent set, not to submit a partial plan.
			result.error = guardResult.errorMessage;
			result.validationRejected = true;
			result.fatal = true;
			callLogger->logCall(turn, day, client.getEndpoint(), requestJson, rawResponse, parsedPayload,
				guardResult.errorCode, guardResult.errorMessage, durationMs, false);
			return result;
		}
		accepted.push_back(task);
	}

	if (parsedPayload["mainHeroId"].isNumber())
		mainHeroId = static_cast<int>(parsedPayload["mainHeroId"].Integer());
	persistState();

	if (parsedPayload["intent"].isString())
		lastIntentSummary = parsedPayload["intent"].String();
	else
		lastIntentSummary = "tasks: " + std::to_string(accepted.size());

	callLogger->logCall(turn, day, client.getEndpoint(), requestJson, rawResponse, parsedPayload,
		"OK", "", durationMs, true);

	result.tasked = true;
	result.tasks = std::move(accepted);
	result.intentSummary = lastIntentSummary;
	return result;
}

LlmLordTurnResult LlmLordController::runTurn(int turn, int day, int week, int dayOfWeek)
{
	LlmLordTurnResult result;

	if (!isLordActive())
	{
		result.error = "lord not active";
		return result;
	}

	if (turn != currentTurn)
	{
		currentTurn = turn;
		callsThisTurn = 0;
	}

	if (callsThisTurn >= maxCallsPerTurn)
	{
		result.error = "per-turn LLM call budget exhausted";
		return result;
	}

	if (!client.isConnected())
	{
		std::string connectError;
		if (!client.connect(connectError))
		{
			result.error = "cannot reach agent service: " + connectError;
			result.fatal = true;
			logGlobal->warn("LlmLord player=%s: %s", player.toString(), result.error);
			return result;
		}
	}

	// Snapshot goes through the fog-filtered exporter; see LlmStateExporter.
	LlmStateExporter exporter(callback);
	JsonNode snapshot = exporter.exportSnapshot(turn, day, week, dayOfWeek);
	snapshot["mainHeroId"].Integer() = mainHeroId;
	JsonNode failures;
	failures.Vector();
	for (const std::string & failure : lastTaskFailures)
	{
		JsonNode item;
		item.String() = failure;
		failures.Vector().push_back(item);
	}
	snapshot["lastTaskFailures"] = failures;
	if (exploreTargetsProvider)
		snapshot["exploreTargets"] = exploreTargetsProvider();

	const JsonNode request = buildPlanningRequest(snapshot, turn);

	JsonNode toolArgs;
	toolArgs["payload"].String() = request.toCompactString();
	toolArgs["tool"].String() = "plan_turn";

	const int64_t started = nowMs();
	JsonNode reply;
	std::string error;
	const bool ok = client.callTool("plan_turn", toolArgs, reply, error);
	const int64_t elapsed = nowMs() - started;

	++callsThisTurn;
	++result.callsUsed;
	persistState();

	if (!ok)
	{
		logGlobal->warn("LlmLord player=%s: plan_turn failed: %s", player.toString(), error);
		// Surface the failure so the human can see the lord is currently degraded
		// instead of silently falling back to native AI.
		broadcaster->publish("(unavailable) " + error, "", false, turn);
		LlmLordTurnResult failed = processAgentReply(request.toCompactString(), error, false, turn, day, elapsed);
		failed.callsUsed = result.callsUsed;
		return failed;
	}

	LlmLordTurnResult processed = processAgentReply(request.toCompactString(), reply.toCompactString(), true, turn, day, elapsed);
	processed.callsUsed = result.callsUsed;

	// Publish the intent for the on-screen / external viewer.
	broadcaster->publish(
		processed.tasked ? processed.intentSummary : ("(rejected) " + processed.error),
		"tasks=" + std::to_string(processed.tasks.size()),
		true,
		turn);

	return processed;
}

LlmLordTurnResult LlmLordController::replanAfterStop(const std::string & stoppedTaskId,
                                                     const std::string & stopReason,
                                                     const JsonNode & stateSnapshot,
                                                     int turn,
                                                     int day,
                                                     bool councilReconvene)
{
	LlmLordTurnResult result;

	if (!isLordActive())
	{
		result.error = "lord not active";
		return result;
	}

	if (turn != currentTurn)
	{
		currentTurn = turn;
		callsThisTurn = 0;
	}

	// An important-event report after both normal planning opportunities were
	// used is allowed as an extra call and must not consume the normal quota.
	// If a normal opportunity remains, this report uses that opportunity instead.
	const bool importantReportExempt = callsThisTurn >= maxCallsPerTurn;
	JsonNode request;
	request.Struct();
	request["tool"].String() = "replan_after_stop";
	request["player"].String() = player.toString();
	request["turn"].Integer() = turn;
	request["reasoningTier"].Integer() = static_cast<int>(lordTier);
	request["maxCallsPerTurn"].Integer() = maxCallsPerTurn;
	request["importantReport"].Bool() = true;
	request["importantReportExempt"].Bool() = importantReportExempt;
	request["council"] = buildCouncilRequest();
	request["councilReconvene"].Bool() = councilReconvene;
	request["stoppedTaskId"].String() = stoppedTaskId;
	request["stopReason"].String() = stopReason;
	JsonNode snapshot = stateSnapshot;
	snapshot["mainHeroId"].Integer() = mainHeroId;
	JsonNode failures;
	failures.Vector();
	for (const std::string & failure : lastTaskFailures)
	{
		JsonNode item;
		item.String() = failure;
		failures.Vector().push_back(item);
	}
	snapshot["lastTaskFailures"] = failures;
	if (exploreTargetsProvider)
		snapshot["exploreTargets"] = exploreTargetsProvider();
	request["state"] = snapshot;
	flattenJsonControlChars(request);

	JsonNode toolArgs;
	toolArgs["payload"].String() = request.toCompactString();
	toolArgs["tool"].String() = "replan_after_stop";

	const int64_t started = nowMs();
	JsonNode reply;
	std::string error;
	const bool ok = client.callTool("replan_after_stop", toolArgs, reply, error);
	const int64_t elapsed = nowMs() - started;

	++result.callsUsed;
	if (!importantReportExempt)
		++callsThisTurn;
	persistState();

	if (!ok)
	{
		LlmLordTurnResult failed = processAgentReply(request.toCompactString(), error, false, turn, day, elapsed);
		failed.callsUsed = result.callsUsed;
		return failed;
	}

	LlmLordTurnResult processed = processAgentReply(request.toCompactString(), reply.toCompactString(), true, turn, day, elapsed);
	processed.callsUsed = result.callsUsed;
	return processed;
}

const std::string & LlmLordController::getLastIntentSummary() const
{
	return lastIntentSummary;
}

void LlmLordController::recordTaskFailure(const std::string & failure)
{
	if (!failure.empty())
	{
		lastTaskFailures.push_back(failure);
		persistState();
	}
}

void LlmLordController::clearTaskFailures()
{
	if (!lastTaskFailures.empty())
	{
		lastTaskFailures.clear();
		persistState();
	}
}

void LlmLordController::setExploreTargetsProvider(std::function<JsonNode()> provider)
{
	exploreTargetsProvider = std::move(provider);
}

void LlmLordController::persistState()
{
	if (!callback)
		return;
	callback->saveLlmLordState(mainHeroId, lastTaskFailures, lordActive, activationLatched,
		currentTurn, callsThisTurn);
}

VCMI_LIB_NAMESPACE_END
