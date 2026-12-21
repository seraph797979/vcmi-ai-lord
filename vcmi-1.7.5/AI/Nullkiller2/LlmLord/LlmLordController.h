/*
 * LlmLordController.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

#include "LlmCallLogger.h"
#include "LlmIntentBroadcaster.h"
#include "LlmLordGuard.h"
#include "LlmMcpClient.h"
#include "LlmTaskSchema.h"
#include "../../../lib/ExtraOptionsInfo.h"
#include <functional>

#include <memory>

VCMI_LIB_NAMESPACE_BEGIN

class CCallback;
class JsonNode;

/// Outcome of one lord turn, fed back to the caller so it can decide whether to
/// let the native AI act instead.
struct LlmLordTurnResult
{
	/// True when the agent produced a usable task batch this turn.
	bool tasked = false;
	/// Tasks that passed schema + guard validation.
	std::vector<LlmTask> tasks;
	/// Human readable summary of what the lord intends, for on-screen display.
	std::string intentSummary;
	/// Reason for failure when `tasked` is false.
	std::string error;
	/// True when schema/state-guard validation rejected the model's plan.
	bool validationRejected = false;
	/// True when the lord cannot continue the turn after a hard LLM/output error.
	bool fatal = false;
	int callsUsed = 0;
};

/// Orchestrates the LLM lord for a single player.
///
/// Responsibilities, in order: decide whether the lord is active this turn,
/// export a fog-filtered snapshot, talk to the agent over MCP, validate the
/// answer in three layers, persist the full exchange, then hand legal tasks
/// back to the executor.
///
/// The native Nullkiller2 target-generation loop stays available as a fallback:
/// if the agent is unreachable or its answer is unusable we simply return
/// `tasked == false` and the caller runs the original behaviour. That keeps the
/// game playable no matter what the LLM does.
class LlmLordController
{
public:
	LlmLordController(CCallback * callback, PlayerColor player, const std::string & logBaseDirectory);
	~LlmLordController();

	/// Reads the LLM options for this match and configures the client.
	void configureFromStartInfo();

	bool isLordActive() const;
	bool isLongTermMemoryEnabled() const;
	ELlmLordMode getLordMode() const;
	ELlmReasoningTier getLordTier() const;

	/// Mode A: latch activation once a human hero or town becomes visible.
	/// Returns true when the lord is (now) active for this player.
	bool updateActivation();

	/// Runs one lord turn: snapshot -> MCP -> validate -> log -> tasks.
	LlmLordTurnResult runTurn(int turn, int day, int week, int dayOfWeek);

	/// Refinement loop after a breakpoint: sends the stop report and asks for a
	/// revised task batch. Same validation and logging as runTurn.
	LlmLordTurnResult replanAfterStop(const std::string & stoppedTaskId,
	                                  const std::string & stopReason,
	                                  const JsonNode & stateSnapshot,
	                                  int turn,
	                                  int day,
	                                  bool councilReconvene = false);

	const std::string & getLastIntentSummary() const;

	/// Records a task that failed during execution; included in the next plan state.
	void recordTaskFailure(const std::string & failure);
	void clearTaskFailures();
	void persistState();
	void setExploreTargetsProvider(std::function<JsonNode()> provider);

private:
	/// Builds the request payload for one planning call.
	JsonNode buildPlanningRequest(const JsonNode & snapshot, int turn) const;
	/// Council mode flags and weekday masks forwarded to the agent.
	JsonNode buildCouncilRequest() const;
	/// Turns an agent reply into validated tasks, logging the exchange.
	LlmLordTurnResult processAgentReply(const std::string & requestJson,
	                                    const std::string & rawResponse,
	                                    bool transportOk,
	                                    int turn,
	                                    int day,
	                                    int64_t durationMs);

	CCallback * callback;
	PlayerColor player;

	LlmMcpClient client;
	std::unique_ptr<LlmLordGuard> guard;
	std::unique_ptr<LlmCallLogger> callLogger;
	std::unique_ptr<LlmIntentBroadcaster> broadcaster;

	bool lordActive = false;
	bool activationLatched = false;
	ELlmLordMode lordMode = ELlmLordMode::DISABLED;
	ELlmReasoningTier lordTier = ELlmReasoningTier::NONE;
	bool longTermMemory = false;
	bool councilMode = false;
	bool allianceMode = false;
	bool lordCouncil = false;
	int councilModeDays = 1 << 6;
	int lordCouncilDays = 1 << 6;
	int maxCallsPerTurn = 8;
	int contextLimit = 20000;
	std::string lastIntentSummary;
	int callsThisTurn = 0;
	int mainHeroId = -1;
	std::vector<std::string> lastTaskFailures;
	std::function<JsonNode()> exploreTargetsProvider;
	int currentTurn = -1;
};

VCMI_LIB_NAMESPACE_END
