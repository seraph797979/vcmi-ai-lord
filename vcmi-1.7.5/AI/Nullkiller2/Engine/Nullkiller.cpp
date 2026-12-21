/*
* Nullkiller.cpp, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/
#include "StdInc.h"
#include "Nullkiller.h"

#include "../../../lib/CConsoleHandler.h"
#include "../../../lib/CPlayerState.h"
#include "../../../lib/VCMIDirs.h"
#include "../../../lib/constants/EntityIdentifiers.h"
#include "../../../lib/entities/ResourceTypeHandler.h"
#include "../../../lib/callback/CCallback.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/entities/hero/CHero.h"
#include "../../../lib/entities/hero/CHeroClass.h"
#include "../../../lib/entities/artifact/ArtifactUtils.h"
#include "../../../lib/constants/NumericConstants.h"
#include "../../../lib/spells/CSpellHandler.h"
#include "../../../lib/mapping/CMap.h"
#include "../../../lib/gameState/CGameState.h"
#include "../../../lib/mapObjects/CGResource.h"
#include "../../../lib/mapObjects/MiscObjects.h"
#include "../../../lib/entities/artifact/CArtifact.h"
#include "../../../lib/entities/artifact/CArtifactInstance.h"
#include "../../../lib/entities/artifact/CArtifactSet.h"
#include "../../../lib/spells/CSpellHandler.h"
#include "../LlmLord/LlmStateExporter.h"
#include "../../lib/StartInfo.h"
#include "../../lib/pathfinder/PathfinderCache.h"
#include "../../lib/pathfinder/PathfinderOptions.h"
#include "../AIGateway.h"
#include "../Behaviors/BuildingBehavior.h"
#include "../Behaviors/BuyArmyBehavior.h"
#include "../Behaviors/CaptureObjectsBehavior.h"
#include "../Behaviors/ClusterBehavior.h"
#include "../Behaviors/DefenceBehavior.h"
#include "../Behaviors/ExplorationBehavior.h"
#include "../Behaviors/GatherArmyBehavior.h"
#include "../Helpers/ExplorationHelper.h"
#include "../Behaviors/RecruitHeroBehavior.h"
#include "../Behaviors/StayAtTownBehavior.h"
#include "../Goals/Invalid.h"
#include "Goals/RecruitHero.h"
#include "../Behaviors/GatherArmyBehavior.h"
#include "../Goals/BuildThis.h"
#include "../Goals/BuyArmy.h"
#include "../Goals/CaptureObject.h"
#include "../Goals/Composition.h"
#include "../Goals/ExecuteHeroChain.h"
#include "../Markers/ExplorationPoint.h"
#include "ResourceTrader.h"
#include <boost/range/algorithm/sort.hpp>

namespace NK2AI
{

using namespace Goals;

namespace
{
	bool ownHeroHasComboMate(const CCallback & cc, const CArtifact * newArtifact)
	{
		if (!newArtifact || newArtifact->getPartOf().empty())
			return false;

		for (const CGHeroInstance * hero : cc.getHeroesInfo())
		{
			if (!hero)
				continue;

			auto checkSlot = [&](const ArtSlotInfo & slot) -> bool
			{
				const CArtifactInstance * instance = slot.getArt();
				const CArtifact * owned = instance ? instance->getType() : nullptr;
				if (!owned)
					return false;
				for (const CArtifact * combinedNew : newArtifact->getPartOf())
					for (const CArtifact * combinedOwned : owned->getPartOf())
						if (combinedNew == combinedOwned)
							return true;
				return false;
			};

			for (const auto & slot : hero->artifactsWorn)
				if (checkSlot(slot.second))
					return true;
			for (const auto & slot : hero->artifactsInBackpack)
				if (checkSlot(slot))
					return true;
		}
		return false;
	}

	std::string describeImportantObject(const CCallback & cc, PlayerColor playerID, const CGObjectInstance * obj, const TResources & missingResources)
	{
		if (!obj)
			return {};

		if (const auto * artifactObject = dynamic_cast<const CGArtifact *>(obj))
		{
			const ArtifactID artifactId = artifactObject->getArtifactType();
			const CArtifact * artifact = artifactId.toArtifact();
			if (!artifact)
				return {};

			if (artifactId == ArtifactID::GRAIL || artifact->isCombined())
				return "神器/组合宝物: " + artifact->getNameTranslated();

			bool highLevel = artifact->getArtClassSerial() == 3 || artifact->getArtClassSerial() == 5;
			if (artifactId == ArtifactID::SPELL_SCROLL)
			{
				const CArtifactInstance * instance = artifactObject->getArtifactInstance();
				if (instance)
				{
					const SpellID spellId = instance->getScrollSpellID();
					const CSpell * spell = spellId.toSpell();
					if (spell && spell->getLevel() >= 4)
						highLevel = true;
				}
			}
			if (highLevel)
				return "4级以上宝物或魔法: " + artifact->getNameTranslated();

			if (ownHeroHasComboMate(cc, artifact))
				return "发现组合宝物其余配件: " + artifact->getNameTranslated();

			return {};
		}

		if (const auto * enemyHero = dynamic_cast<const CGHeroInstance *>(obj))
		{
			if (cc.getPlayerRelations(playerID, enemyHero->getOwner()) != PlayerRelations::ENEMIES)
				return {};

			const CGHeroInstance * nearestHero = nullptr;
			double nearestDistance = std::numeric_limits<double>::max();
			for (const CGHeroInstance * ownHero : cc.getHeroesInfo())
			{
				if (!ownHero)
					continue;
				const double distance = enemyHero->visitablePos().dist2d(ownHero->visitablePos());
				if (distance < nearestDistance)
				{
					nearestDistance = distance;
					nearestHero = ownHero;
				}
			}

			if (nearestHero && enemyHero->getTotalStrength() > nearestHero->getTotalStrength())
				return "强敌: " + enemyHero->getNameTranslated() + " near " + nearestHero->getNameTranslated();
			return {};
		}

		if (const auto * town = dynamic_cast<const CGTownInstance *>(obj))
		{
			if (town->getOwner() == playerID)
				return {};

			const uint64_t defenseStrength = town->getUpperArmy() ? town->getUpperArmy()->getArmyStrength() : 0;
			for (const CGHeroInstance * ownHero : cc.getHeroesInfo())
			{
				// 20% acceptable loss: require a 25% strength margin as a conservative proxy.
				if (ownHero && isSafeToVisit(ownHero, defenseStrength, 1.25f))
					return "空城: " + town->getNameTranslated() + " capturable by " + ownHero->getNameTranslated();
			}
			return {};
		}

		if (const auto * mine = dynamic_cast<const CGMine *>(obj))
		{
			if (mine->producedResource != GameResID::NONE && missingResources[mine->producedResource] > 0)
				return "缺少的资源: " + LIBRARY->resourceTypeHandler->getByIndex(mine->producedResource)->getNameTranslated();
			return {};
		}

		if (const auto * resource = dynamic_cast<const CGResource *>(obj))
		{
			if (resource->resourceID() != GameResID::NONE && missingResources[resource->resourceID()] > 0)
				return "缺少的资源: " + LIBRARY->resourceTypeHandler->getByIndex(resource->resourceID())->getNameTranslated();
			return {};
		}

		return {};
	}
}

// while we play vcmieagles graph can be shared
std::unique_ptr<ObjectGraph> Nullkiller::baseGraph;

Nullkiller::Nullkiller()
	: activeHero(nullptr)
	, scanDepth(ScanDepth::MAIN_FULL)
	, useHeroChain(true)
	, memory(std::make_unique<AIMemory>())
{

}

Nullkiller::~Nullkiller() = default;

bool canUseOpenMap(const std::shared_ptr<CCallback>& cb, const PlayerColor playerID)
{
	if(!cb->getStartInfo()->extraOptionsInfo.cheatsAllowed)
	{
		return false;
	}

	const TeamState * team = cb->getPlayerTeam(playerID);

	const auto hasHumanInTeam = vstd::contains_if(
		team->players,
		[cb](const PlayerColor teamMateID) -> bool
		{
			return cb->getPlayerState(teamMateID)->isHuman();
		}
	);

	return !hasHumanInTeam;
}

void Nullkiller::init(const std::shared_ptr<CCallback> & cbInput, AIGateway * aiGwInput)
{
	cc = cbInput;
	aiGw = aiGwInput;
	playerID = aiGwInput->playerID;

	settings = std::make_unique<Settings>(cc->getStartInfo()->difficulty);

	PathfinderOptions pathfinderOptions(*cc);
	pathfinderOptions.useTeleportTwoWay = true;
	pathfinderOptions.useTeleportOneWay = settings->isOneWayMonolithUsageAllowed();
	pathfinderOptions.useTeleportOneWayRandom = settings->isOneWayMonolithUsageAllowed();

	pathfinderCache = std::make_unique<PathfinderCache>(cc.get(), pathfinderOptions);

	if(canUseOpenMap(cc, playerID))
	{
		useObjectGraph = settings->isObjectGraphAllowed();
		openMap = settings->isOpenMap() || useObjectGraph;
	}
	else
	{
		useObjectGraph = false;
		openMap = false;
	}

	baseGraph.reset();
	priorityEvaluator.reset(new PriorityEvaluator(this));
	priorityEvaluators.reset(
		new SharedPool<PriorityEvaluator>(
			[&]()->std::unique_ptr<PriorityEvaluator>
			{
				return std::make_unique<PriorityEvaluator>(this);
			}));

	dangerHitMap.reset(new DangerHitMapAnalyzer(this));
	buildAnalyzer.reset(new BuildAnalyzer(this));
	objectClusterizer.reset(new ObjectClusterizer(this));
	dangerEvaluator.reset(new FuzzyHelper(this));
	pathfinder.reset(new AIPathfinder(this));
	armyManager.reset(new ArmyManager(cc.get(), this));
	heroManager.reset(new HeroManager(cc.get(), this));
	decomposer.reset(new DeepDecomposer(this));
	armyFormation.reset(new ArmyFormation(cc, this));

	// The lord is only instantiated when the player enabled it, so a normal match
	// with the feature off keeps the exact native code path (no extra allocations,
	// no HTTP client, no behaviour change).
	if (cc->getStartInfo()->extraOptionsInfo.llmLordEnabled)
	{
		llmLord = std::make_unique<LlmLordController>(cc.get(), playerID, VCMIDirs::get().userLogsPath().string());
		llmLord->setExploreTargetsProvider([this]() { return buildLlmExploreTargets(); });
		llmLord->configureFromStartInfo();
		logAi->info("LLM_LORD: enabled for %s (mode=%d tier=%d memory=%d)",
			playerID.toString(),
			static_cast<int>(llmLord->getLordMode()),
			static_cast<int>(llmLord->getLordTier()),
			llmLord->isLongTermMemoryEnabled() ? 1 : 0);
	}
	else
	{
		logAi->info("LLM_LORD: disabled for %s, native AI only", playerID.toString());
	}
}

bool Nullkiller::isLlmLordActive() const
{
	return llmLord && llmLord->isLordActive();
}

void Nullkiller::updateStateForChain()
{
	updateState();
}

JsonNode Nullkiller::buildLlmExploreTargets()
{
	JsonNode targets;
	targets.Vector();
	for (const CGHeroInstance * hero : cc->getHeroesInfo())
	{
		if (!hero)
			continue;
		ExplorationHelper helper(hero, this);
		// Use the same deeper frontier scan as ExplorationBehavior. A radius of
		// 1 only returns the immediately adjacent tile and makes the lord look
		// like it is standing still at the town gate.
		if (!helper.scanSector(30) && !helper.scanMap())
			continue;
		const int3 tile = helper.getBestTile();
		if (tile.x < 0 || tile.y < 0 || tile.z < 0)
			continue;
		JsonNode item;
		item.Struct();
		item["heroId"].Integer() = hero->id.getNum();
		item["x"].Integer() = tile.x;
		item["y"].Integer() = tile.y;
		item["z"].Integer() = tile.z;
		targets.Vector().push_back(item);
	}
	return targets;
}

bool Nullkiller::acquireLlmTasks()
{
	pendingLlmTasks.clear();

	if (!llmLord)
		return false;

	// Mode A: the lord only starts once a human is actually spotted.
	const bool wasActive = llmLord->isLordActive();
	if (!llmLord->updateActivation())
	{
		// Trace the native phase explicitly: without this line there is no way to
		// tell "lord not triggered yet" apart from "lord failed to plan".
		if (!wasActive)
			logAi->info("LLM_LORD: not active yet, running native AI this turn");
		return false;
	}

	const int turn = cc->getDate(Date::DAY);
	const int dayOfWeek = cc->getDate(Date::DAY_OF_WEEK);
	const int week = cc->getDate(Date::WEEK);

	logAi->info("LLM_LORD: active, requesting plan (turn=%d dayOfWeek=%d)", turn, dayOfWeek);

	LlmLordTurnResult result = llmLord->runTurn(turn, turn, week, dayOfWeek);

	if (!result.tasked)
	{
		// The user turned the AI lord on: if the model produced nothing usable the
		// turn must fail loudly. Quietly running the original AI here is exactly the
		// silent downgrade the user rejected - the lord would look enabled while the
		// game was actually played by the native AI.
		const std::string reason = result.error.empty() ? "no reason given" : result.error;

		// Repeating the same error every turn floods the log, so the first failure and
		// every change of reason are reported as errors, the rest follow as errors with
		// the turn number but without stack context.
		if (reason != lastLlmFailureReason)
		{
			logAi->error("LLM_LORD: FAILED to obtain a plan from the model, native AI is NOT used. "
				"Turn %d is skipped for %s. Reason: %s", turn, playerID.toString(), reason);
			lastLlmFailureReason = reason;
		}
		else
		{
			logAi->error("LLM_LORD: model still failing on turn %d (%s); the lord keeps retrying", turn, reason);
		}

		llmTurnFailed = true;
		if (result.validationRejected)
			reportFatalErrorAndTerminate("LLM plan was rejected by validation: " + reason);
		if (result.fatal)
			reportFatalErrorAndTerminate("LLM plan failed: " + reason);
		return false;
	}

	// A working plan clears the failure state, so the next failure is reported afresh.
	llmTurnFailed = false;
	lastLlmFailureReason.clear();
	if (llmLord)
		llmLord->clearTaskFailures();

	pendingLlmTasks = std::move(result.tasks);
	if (pendingLlmTasks.empty())
	{
		logAi->warn("LLM_LORD: model returned an empty task list on turn %d; native AI is NOT used", turn);
		llmTurnFailed = true;
		return false;
	}
	logAi->info("LLM_LORD: issued %d task(s): %s",
		static_cast<int>(pendingLlmTasks.size()), result.intentSummary);

	return !pendingLlmTasks.empty();
}

void Nullkiller::updateCriticalCouncilEvents()
{
	if (!cc)
		return;

	const int day = cc->getDate(Date::DAY);
	if (day != criticalEventDay)
	{
		criticalEventDay = day;
		lostTownIdsToday.clear();
		twoTownLossReportedToday = false;
	}

	std::set<int> currentTownIds;
	int firstTownId = -1;
	for (const CGTownInstance * town : cc->getTownsInfo())
	{
		if (!town)
			continue;
		const int id = town->id.getNum();
		currentTownIds.insert(id);
		if (firstTownId < 0)
			firstTownId = id;
	}
	if (initialMainTownId < 0)
	{
		// Prefer the map's designated main town over "first town in the list".
		if (const auto playerId = cc->getPlayerID())
		{
			const CGameState & gameState = static_cast<const IGameInfoCallback &>(*cc).gameState();
			const int3 mainPos = gameState.getMap().players[playerId->getNum()].posOfMainTown;
			if (mainPos.isValid())
			{
				for (const CGTownInstance * town : cc->getTownsInfo())
				{
					if (town && (town->visitablePos() == mainPos || town->anchorPos() == mainPos))
					{
						initialMainTownId = town->id.getNum();
						break;
					}
				}
			}
		}
		if (initialMainTownId < 0)
			initialMainTownId = firstTownId;
	}

	if (!knownTownIds.empty())
	{
		for (const int id : knownTownIds)
			if (!currentTownIds.count(id))
				lostTownIdsToday.insert(id);
	}

	bool critical = false;
	std::string reason;
	if (initialMainTownId >= 0 && !initialMainTownLossReported && !currentTownIds.count(initialMainTownId))
	{
		initialMainTownLossReported = true;
		critical = true;
		reason = "initial main town lost";
	}
	if (!twoTownLossReportedToday && lostTownIdsToday.size() >= 2)
	{
		twoTownLossReportedToday = true;
		critical = true;
		reason = "two towns lost in one day";
	}

	std::set<int> currentHeroIds;
	int strongestHeroId = -1;
	uint64_t strongestStrength = 0;
	for (const CGHeroInstance * hero : cc->getHeroesInfo())
	{
		if (!hero)
			continue;
		currentHeroIds.insert(hero->id.getNum());
		const uint64_t strength = hero->getTotalStrength();
		if (strength > strongestStrength)
		{
			strongestStrength = strength;
			strongestHeroId = hero->id.getNum();
		}
	}
	if (knownStrongestHeroId >= 0 && !currentHeroIds.count(knownStrongestHeroId))
	{
		critical = true;
		reason = "strongest hero defeated";
	}
	knownStrongestHeroId = strongestHeroId;
	knownTownIds = currentTownIds;

	if (critical)
	{
		pendingCouncilReconvene = true;
		if (pendingImportantReport.empty())
		{
			pendingImportantReport = "critical council event: " + reason;
			pendingImportantTaskId = "critical";
		}
		logAi->warn("LLM_REPORT critical council event: %s", reason.c_str());
	}
}

bool Nullkiller::executeLlmTask(const LlmTask & task)
{
	lastLlmTaskFailureDetail.clear();
	const CGHeroInstance * hero = nullptr;
	for (const CGHeroInstance * candidate : cc->getHeroesInfo())
	{
		if (candidate && candidate->id.getNum() == task.heroId)
		{
			hero = candidate;
			break;
		}
	}

	if (!hero)
	{
		logAi->warn("LLM_TASK %s: hero %d not found", task.taskId, task.heroId);
		return false;
	}

	auto transferTargetScroll = [&](const std::string & taskId, int sourceId, int destId, int spellId) -> bool
	{
		const CGHeroInstance * source = nullptr;
		const CGHeroInstance * dest = nullptr;
		for (const CGHeroInstance * candidate : cc->getHeroesInfo())
			if (candidate)
			{
				if (candidate->id.getNum() == sourceId)
					source = candidate;
				if (candidate->id.getNum() == destId)
					dest = candidate;
			}
		if (!source || !dest || spellId < 0)
		{
			logAi->warn("LLM task %s: scroll transfer invalid source=%d dest=%d spell=%d", taskId.c_str(), sourceId, destId, spellId);
			return false;
		}
		const ArtifactPosition sourcePos = source->getScrollPos(SpellID(spellId), false);
		const CArtifactInstance * scroll = sourcePos == ArtifactPosition::PRE_FIRST ? nullptr : source->getArt(sourcePos);
		if (!scroll)
		{
			logAi->warn("LLM task %s: source hero %d has no scroll for spell %d", taskId.c_str(), sourceId, spellId);
			return false;
		}
		const ArtifactPosition destPos = ArtifactUtils::getArtAnyPosition(dest, scroll->getTypeId());
		if (destPos == ArtifactPosition::PRE_FIRST)
		{
			logAi->warn("LLM task %s: destination hero %d has no slot for scroll %d", taskId.c_str(), destId, spellId);
			return false;
		}
		cc->swapArtifacts(ArtifactLocation(source->id, sourcePos), ArtifactLocation(dest->id, destPos));
		if (dest->getScrollPos(SpellID(spellId), false) == ArtifactPosition::PRE_FIRST)
		{
			logAi->warn("LLM_TASK %s: scroll transfer request did not land on hero %d", taskId.c_str(), destId);
			return false;
		}
		logAi->info("LLM_TASK %s: transferred scroll of spell %d from hero %d to hero %d", taskId.c_str(), spellId, sourceId, destId);
		return true;
	};

	// Snapshot the hero before execution so the log can show whether the plan
	// actually moved it, and by how much. This is the only place where "the lord
	// decided X" can be tied to "the hero did Y".
	const int3 posBefore = hero->visitablePos();
	const int64_t mpBefore = static_cast<int64_t>(hero->movementPointsRemaining());
	const uint64_t armyStrengthBefore = hero->getArmyStrength();
	std::set<int> visibleBefore;
	for (const CGObjectInstance * object : cc->getAllVisitableObjs())
		if (object)
			visibleBefore.insert(object->id.getNum());
	logAi->info("LLM_TASK %s: start hero=%d type=%s from=(%d,%d,%d) mp=%lld",
		task.taskId, task.heroId, LlmTaskSchema::taskTypeToString(task.taskType),
		posBefore.x, posBefore.y, posBefore.z, static_cast<long long>(mpBefore));

	auto resolveTargetObject = [&](const LlmTask & llmTask) -> const CGObjectInstance *
	{
		if (llmTask.targetId >= 0)
		{
			if (const CGObjectInstance * byId = cc->getObj(ObjectInstanceID(llmTask.targetId), false))
				return byId;
		}

		const int3 targetTile(llmTask.targetX, llmTask.targetY, llmTask.targetZ);
		const CGObjectInstance * fallback = nullptr;
		for (const CGObjectInstance * object : cc->getVisitableObjs(targetTile, false))
		{
			if (!object || object->ID == Obj::HERO)
				continue;
			fallback = object;
		}

		if (fallback)
		{
			logAi->warn("LLM task %s: targetId %d unusable; resolved object %d at (%d,%d,%d) from coordinates",
				llmTask.taskId, llmTask.targetId, fallback->id.getNum(),
				targetTile.x, targetTile.y, targetTile.z);
		}
		return fallback;
	};

	auto reportImportant = [&](const std::string & reason)
	{
		if (reason.empty() || !pendingImportantReport.empty())
			return;
		pendingImportantReport = reason;
		pendingImportantTaskId = task.taskId;
		logAi->warn("LLM_REPORT task=%s important event: %s", task.taskId, reason.c_str());
	};

	// Map the task type onto goals the existing execution layer already knows how
	// to realise. Pathfinding, movement point handling and combat stay untouched.
	Goals::TSubgoal goal;

	switch (task.taskType)
	{
		case ELlmTaskType::EXPLORE_AND_GATHER:
		{
			auto runNativeLoop = [&](bool allowBattles, bool allowCapture) -> bool
			{
				bool any = false;
				for (int step = 0; step < 32; ++step)
				{
					if (hero->movementPointsRemaining() <= task.reserveMovement)
						break;

					// The previous child task (visit_object/capture_mine) may
					// have changed the hero position without refreshing the
					// pathfinder cache used by the next behavior decompose.
					updateState();
					Goals::TSubgoal selected;
					if (allowCapture)
					{
						const Goals::TGoalVec captureTasks = CaptureObjectsBehavior().decompose(this);
						for (const Goals::TSubgoal & candidate : captureTasks)
						{
							if (!candidate || !candidate->asTask()->isObjectAffected(ObjectInstanceID(task.heroId)))
								continue;
							if (!allowBattles)
							{
								const Goals::ExecuteHeroChain * chain = dynamic_cast<const Goals::ExecuteHeroChain *>(candidate.get());
								if (!chain || chain->getPath().getTotalDanger() > 0)
									continue;
							}
							selected = candidate;
							break;
						}
					}

					if (!selected)
					{
						const Goals::TGoalVec exploreTasks = ExplorationBehavior().decompose(this);
						for (const Goals::TSubgoal & candidate : exploreTasks)
						{
							if (candidate && candidate->asTask()->isObjectAffected(ObjectInstanceID(task.heroId)))
							{
								selected = candidate;
								break;
							}
						}
					}

					if (!selected)
						break;
					logAi->info("LLM_TASK %s: native %s step %d -> %s",
						task.taskId, allowCapture ? "explore_and_gather" : "explore", step + 1,
						selected->toString().c_str());
					const int3 posBefore = hero->visitablePos();
					if (!executeTask(taskptr(*selected)))
					{
						lastLlmTaskFailureDetail = "native explore_and_gather step failed: " + selected->toString();
						break;
					}
					// Native goals are evaluated against current paths. Without
					// refreshing state/pathfinder between goals, the same stale
					// ExecuteHeroChain can fail repeatedly ("Expected hero ... cannot
					// arrive") and our loop would spin until the step cap.
					updateState();
					if (hero->visitablePos() == posBefore)
					{
						lastLlmTaskFailureDetail = "native explore_and_gather task made no movement: " + selected->toString();
						logAi->warn("LLM_TASK %s: %s", task.taskId, lastLlmTaskFailureDetail.c_str());
						break;
					}
					any = true;
					if (!pendingImportantReport.empty())
						break;
				}
				return any;
			};

			bool any = false;
			if (task.options.empty())
			{
				any = runNativeLoop(task.allowBattles, true);
			}
			else
			{
				for (const LlmTaskOption & option : task.options)
				{
					if (hero->movementPointsRemaining() <= task.reserveMovement || !pendingImportantReport.empty())
						break;

					if (option.action == "explore_and_gather")
					{
						if (runNativeLoop(option.allowBattles, true))
							any = true;
					}
					else if (option.action == "explore")
					{
						if (runNativeLoop(option.allowBattles, false))
							any = true;
					}
					else if (option.action == "hold")
					{
						logAi->info("LLM_TASK %s: hold option selected; no movement", task.taskId);
						any = true;
						break;
					}
					else
					{
						LlmTask child = task;
						child.taskId = task.taskId + ":" + option.action;
						child.options.clear();
						child.targetId = option.targetId;
						child.townId = option.townId;
						child.allowBattles = option.allowBattles;

						if (option.action == "capture_mine")
							child.taskType = ELlmTaskType::CAPTURE_MINE;
						else if (option.action == "visit_object")
							child.taskType = ELlmTaskType::VISIT_OBJECT;
						else if (option.action == "defend_town")
							child.taskType = ELlmTaskType::DEFEND_TOWN;
						else if (option.action == "gather_army")
							child.taskType = ELlmTaskType::GATHER_ARMY;
						else if (option.action == "upgrade_creatures")
							child.taskType = ELlmTaskType::UPGRADE_CREATURES;
						else
						{
							logAi->warn("LLM_TASK %s: unknown directive option '%s'", task.taskId, option.action.c_str());
							continue;
						}
						if (executeLlmTask(child))
							any = true;
						updateState();
					}
				}
			}

			if (!any)
			{
				if (lastLlmTaskFailureDetail.empty())
					lastLlmTaskFailureDetail = "native explore_and_gather produced no safe executable task";
				logAi->warn("LLM task %s: %s", task.taskId, lastLlmTaskFailureDetail.c_str());
				return false;
			}
			logAi->info("LLM_TASK %s: explore_and_gather finished native loop", task.taskId);
			return true;
		}

		case ELlmTaskType::EXPLORE:
		case ELlmTaskType::MOVE_AND_HOLD:
		case ELlmTaskType::RETREAT_TO_TOWN:
		{
			if (task.taskType == ELlmTaskType::EXPLORE && (task.targetX < 0 || task.targetY < 0))
			{
				const Goals::TGoalVec exploreTasks = ExplorationBehavior().decompose(this);
				for (const Goals::TSubgoal & candidate : exploreTasks)
				{
					if (candidate && candidate->asTask()->isObjectAffected(ObjectInstanceID(task.heroId)))
					{
						goal = candidate;
						break;
					}
				}
				if (!goal && !exploreTasks.empty())
					goal = exploreTasks.front();
				if (!goal)
				{
					lastLlmTaskFailureDetail = "explore target omitted; original ExplorationBehavior produced no task";
					logAi->warn("LLM task %s: %s", task.taskId, lastLlmTaskFailureDetail.c_str());
					return false;
				}
				logAi->info("LLM_TASK %s: explore target omitted; using original ExplorationBehavior goal %s",
					task.taskId, goal->toString().c_str());
				break;
			}

			const int3 targetTile(task.targetX, task.targetY, task.targetZ);
			if (task.taskType == ELlmTaskType::EXPLORE && targetTile == hero->visitablePos())
			{
				lastLlmTaskFailureDetail = "explore target is the hero's current tile (" +
					std::to_string(targetTile.x) + "," + std::to_string(targetTile.y) + "," +
					std::to_string(targetTile.z) + ")";
				logAi->warn("LLM task %s: %s", task.taskId, lastLlmTaskFailureDetail.c_str());
				return false;
			}
			std::vector<AIPath> paths;
			pathfinder->calculatePathInfo(paths, targetTile, isObjectGraphAllowed());

			const AIPath * bestPath = nullptr;
			for (const AIPath & path : paths)
			{
				if (!path.targetHero || path.targetHero->id.getNum() != task.heroId)
					continue;
				if (path.nodes.empty())
					continue;
				if (!bestPath || path.movementCost() < bestPath->movementCost())
					bestPath = &path;
			}

			if (!bestPath)
			{
				lastLlmTaskFailureDetail = "no path for hero " + std::to_string(task.heroId) +
					" to (" + std::to_string(targetTile.x) + "," + std::to_string(targetTile.y) + "," +
					std::to_string(targetTile.z) + ")";
				logAi->warn("LLM task %s: %s", task.taskId, lastLlmTaskFailureDetail.c_str());
				return false;
			}

			goal = sptr(ExecuteHeroChain(*bestPath));
			break;
		}

		case ELlmTaskType::CAPTURE_MINE:
		case ELlmTaskType::VISIT_OBJECT:
		{
			const CGObjectInstance * target = resolveTargetObject(task);
			if (!target)
			{
				logAi->warn("LLM task %s: target object not visible (targetId=%d at (%d,%d,%d))",
					task.taskId, task.targetId, task.targetX, task.targetY, task.targetZ);
				reportImportant("目标消失: target object not visible (targetId=" + std::to_string(task.targetId) + ")");
				return false;
			}

			std::vector<AIPath> paths;
			pathfinder->calculatePathInfo(paths, target->visitablePos(), isObjectGraphAllowed());
			Goals::TGoalVec visitGoals = CaptureObjectsBehavior::getVisitGoals(paths, this, target, true);
			Goals::TGoalVec heroGoals;
			for (const Goals::TSubgoal & candidate : visitGoals)
			{
				if (!candidate || candidate->invalid() || !candidate->isElementar())
					continue;
				const std::vector<ObjectInstanceID> affected = candidate->asTask()->getAffectedObjects();
				bool affectsHero = false;
				for (const ObjectInstanceID & objectId : affected)
				{
					if (objectId.getNum() == task.heroId)
					{
						affectsHero = true;
						break;
					}
				}
				if (affectsHero)
					heroGoals.push_back(candidate);
			}

			if (heroGoals.empty())
			{
				lastLlmTaskFailureDetail = "no executable native task for hero " +
					std::to_string(task.heroId) + " to object " + std::to_string(target->id.getNum()) +
					" (" + target->getObjectName() + ")";
				logAi->warn("LLM task %s: %s", task.taskId, lastLlmTaskFailureDetail.c_str());
				return false;
			}

			goal = heroGoals.front();
			break;
		}

		case ELlmTaskType::DEFEND_TOWN:
		{
			const Goals::TGoalVec defenceTasks = DefenceBehavior().decompose(this);
			for (const Goals::TSubgoal & candidate : defenceTasks)
			{
				if (candidate && candidate->asTask()->isObjectAffected(ObjectInstanceID(task.townId)))
				{
					goal = candidate;
					break;
				}
			}
			if (!goal)
			{
				logAi->warn("LLM task %s: DefenceBehavior produced no task for town %d", task.taskId, task.townId);
				return false;
			}
			break;
		}

		case ELlmTaskType::LEARN_SPELL:
		case ELlmTaskType::TEACH_SPELL:
		{
			const CGHeroInstance * targetHero = nullptr;
			int3 targetTile;
			if (task.taskType == ELlmTaskType::TEACH_SPELL)
			{
				for (const CGHeroInstance * candidate : cc->getHeroesInfo())
					if (candidate && candidate->id.getNum() == task.targetId)
					{
						targetHero = candidate;
						break;
					}
				if (!targetHero)
				{
					logAi->warn("LLM task %s: teacher hero %d not owned", task.taskId, task.targetId);
					return false;
				}
				if (!hero->hasSpellbook() || !targetHero->hasSpellbook())
				{
					logAi->warn("LLM task %s: Scholar exchange requires spellbooks (student=%d teacher=%d)",
						task.taskId, hero->hasSpellbook() ? 1 : 0, targetHero->hasSpellbook() ? 1 : 0);
					return false;
				}
				targetTile = targetHero->visitablePos();
			}
			else
			{
				const CGTownInstance * town = nullptr;
				for (const CGTownInstance * candidate : cc->getTownsInfo())
					if (candidate && candidate->id.getNum() == task.townId)
					{
						town = candidate;
						break;
					}
				if (!town)
				{
					logAi->warn("LLM task %s: town %d not owned", task.taskId, task.townId);
					return false;
				}
				targetTile = town->visitablePos();

				if (task.taskType == ELlmTaskType::LEARN_SPELL)
				{
					int requiredWisdom = 1;
					if (task.spellId >= 0)
					{
						const spells::Spell * spell = LIBRARY->spellh->getById(SpellID(task.spellId));
						if (!spell)
						{
							logAi->warn("LLM task %s: unknown spell %d", task.taskId, task.spellId);
							return false;
						}
						const int spellLevel = spell->getLevel();
						requiredWisdom = spellLevel <= 3 ? 1 : (spellLevel == 4 ? 2 : 3);
					}
					if (hero->getSecSkillLevel(SecondarySkill::WISDOM) < requiredWisdom)
					{
						logAi->warn("LLM task %s: hero %d lacks required Wisdom level %d",
							task.taskId, task.heroId, requiredWisdom);
						return false;
					}
				}
			}

			std::vector<AIPath> paths;
			pathfinder->calculatePathInfo(paths, targetTile, isObjectGraphAllowed());
			const AIPath * bestPath = nullptr;
			for (const AIPath & path : paths)
			{
				if (path.targetHero && path.targetHero->id.getNum() == task.heroId)
				{
					if (!bestPath || path.movementCost() < bestPath->movementCost())
						bestPath = &path;
				}
			}
			if (!bestPath)
			{
				logAi->warn("LLM task %s: no path for hero %d to target (%d,%d,%d)",
					task.taskId, task.heroId, targetTile.x, targetTile.y, targetTile.z);
				return false;
			}
			goal = task.taskType == ELlmTaskType::TEACH_SPELL
				? sptr(ExecuteHeroChain(*bestPath, targetHero))
				: sptr(ExecuteHeroChain(*bestPath));
			break;
		}

		case ELlmTaskType::TRANSFER_SCROLL:
		{
			const CGHeroInstance * source = nullptr;
			const CGHeroInstance * dest = nullptr;
			for (const CGHeroInstance * candidate : cc->getHeroesInfo())
			{
				if (!candidate)
					continue;
				if (candidate->id.getNum() == task.heroId)
					source = candidate;
				if (candidate->id.getNum() == task.targetId)
					dest = candidate;
			}
			if (!source || !dest)
			{
				logAi->warn("LLM task %s: transfer heroes not found (%d -> %d)", task.taskId, task.heroId, task.targetId);
				return false;
			}
			if (!source->hasSpellbook() || !dest->hasSpellbook())
			{
				logAi->warn("LLM task %s: scroll transfer requires both heroes to have a spellbook", task.taskId);
				return false;
			}
			if (source->getScrollPos(SpellID(task.spellId), false) == ArtifactPosition::PRE_FIRST)
			{
				logAi->warn("LLM task %s: source hero has no scroll for spell %d", task.taskId, task.spellId);
				return false;
			}

			if (source->getVisitedTown() && source->getVisitedTown() == dest->getVisitedTown())
				return transferTargetScroll(task.taskId, task.heroId, task.targetId, task.spellId);

			std::vector<AIPath> paths;
			pathfinder->calculatePathInfo(paths, dest->visitablePos(), isObjectGraphAllowed());
			const AIPath * bestPath = nullptr;
			for (const AIPath & path : paths)
			{
				if (path.targetHero && path.targetHero->id.getNum() == task.heroId)
					if (!bestPath || path.movementCost() < bestPath->movementCost())
						bestPath = &path;
			}
			if (!bestPath)
			{
				logAi->warn("LLM task %s: no path for source hero %d to destination %d",
					task.taskId, task.heroId, task.targetId);
				return false;
			}
			// Spend movement to meet the target hero and open the original
			// hero-exchange window; the scroll swap happens after that path.
			goal = sptr(ExecuteHeroChain(*bestPath, dest));
			break;
		}

		case ELlmTaskType::GATHER_ARMY:
		case ELlmTaskType::UPGRADE_CREATURES:
		{
			const Goals::TGoalVec gatherTasks = GatherArmyBehavior().decompose(this);
			for (const Goals::TSubgoal & candidate : gatherTasks)
			{
				if (!candidate)
					continue;
				const std::string description = candidate->toString();
				const bool isUpgrade = description.find("Army upgrade") != std::string::npos;
				if (task.taskType == ELlmTaskType::UPGRADE_CREATURES ? isUpgrade : !isUpgrade)
				{
					goal = candidate;
					break;
				}
			}
			if (!goal)
			{
				logAi->warn("LLM task %s: no %s task from GatherArmyBehavior",
					task.taskId, task.taskType == ELlmTaskType::UPGRADE_CREATURES ? "upgrade" : "gather");
				return false;
			}
			break;
		}

		case ELlmTaskType::RECRUIT_HERO:
		{
			const CGTownInstance * town = nullptr;
			for (const CGTownInstance * candidate : cc->getTownsInfo())
			{
				if (candidate && candidate->id.getNum() == task.townId)
				{
					town = candidate;
					break;
				}
			}
			if (!town)
			{
				logAi->warn("LLM task %s: town %d not owned", task.taskId, task.townId);
				return false;
			}

			if (cc->getResourceAmount()[EGameResID::GOLD] < GameConstants::HERO_GOLD_COST)
			{
				lastLlmTaskFailureDetail = "not enough gold for hero hire: have " +
					std::to_string(cc->getResourceAmount()[EGameResID::GOLD]) +
					", need " + std::to_string(GameConstants::HERO_GOLD_COST);
				logAi->warn("LLM task %s: %s", task.taskId, lastLlmTaskFailureDetail.c_str());
				return false;
			}

			auto resourceSpecialty = [](const CGHeroInstance * h, const std::string & resource) -> bool
			{
				if (!h || !h->getHeroType())
					return false;
				for (const auto & bonus : h->getHeroType()->specialty)
				{
					if (!bonus || bonus->type != BonusType::GENERATE_RESOURCE)
						continue;
					if (resource.empty())
						return true;
					if (const ResourceType * res = LIBRARY->resourceTypeHandler->getByIndex(bonus->subtype.getNum()))
						if (res->getJsonKey() == resource)
							return true;
				}
				return false;
			};

			const CGHeroInstance * chosen = nullptr;
			if (!task.heroChoices.empty())
			{
				for (const LlmHeroChoice & choice : task.heroChoices)
				{
					if (choice.need == "skip")
					{
						logAi->info("LLM_TASK %s: recruit_hero skipped by strategy '%s'", task.taskId, choice.need.c_str());
						return true;
					}

					const CGHeroInstance * best = nullptr;
					int bestScore = -1;
					for (const CGHeroInstance * candidate : cc->getAvailableHeroes(town))
					{
						if (!candidate || !candidate->getHeroClass() || !candidate->getHeroType())
							continue;
						if (!choice.heroName.empty() && candidate->getNameTranslated() != choice.heroName)
							continue;
						const bool isMagic = candidate->getHeroClass()->isMagicHero();
						if (choice.classType == "magic" && !isMagic)
							continue;
						if (choice.classType == "might" && isMagic)
							continue;
						if (choice.factionId >= 0 && candidate->getFactionID().getNum() != choice.factionId)
							continue;
						if (choice.requiredSkillId >= 0)
						{
							bool hasSkill = false;
							for (const auto & skillEntry : candidate->getHeroType()->secSkillsInit)
								if (skillEntry.second > 0 && skillEntry.first.getNum() == choice.requiredSkillId)
									hasSkill = true;
							if (!hasSkill)
								continue;
						}
						if (choice.requiredSpellId >= 0)
						{
							bool hasSpell = false;
							for (const SpellID & spellId : candidate->getHeroType()->spells)
								if (spellId.getNum() == choice.requiredSpellId)
									hasSpell = true;
							if (!hasSpell)
								continue;
						}
						if (choice.need == "resource_producer" && !resourceSpecialty(candidate, choice.resourceType))
							continue;

						int score = 0;
						if (choice.need == "magic")
							score = static_cast<int>(candidate->getPrimSkillLevel(PrimarySkill::SPELL_POWER) + candidate->getPrimSkillLevel(PrimarySkill::KNOWLEDGE));
						else if (choice.need == "early_clear" || choice.need == "combat")
							score = static_cast<int>(candidate->getPrimSkillLevel(PrimarySkill::ATTACK) + candidate->getPrimSkillLevel(PrimarySkill::DEFENSE));
						else
							score = static_cast<int>(candidate->getPrimSkillLevel(PrimarySkill::ATTACK) + candidate->getPrimSkillLevel(PrimarySkill::DEFENSE) +
								candidate->getPrimSkillLevel(PrimarySkill::SPELL_POWER) + candidate->getPrimSkillLevel(PrimarySkill::KNOWLEDGE));
						if (score > bestScore)
						{
							best = candidate;
							bestScore = score;
						}
					}
					if (best)
					{
						chosen = best;
						logAi->info("LLM_TASK %s: recruit_hero selected hero=%d for need=%s", task.taskId, chosen->id.getNum(), choice.need.c_str());
						break;
					}
				}
			}
			if (!chosen && task.targetId >= 0)
			{
				for (const CGHeroInstance * candidate : cc->getAvailableHeroes(town))
					if (candidate && candidate->id.getNum() == task.targetId)
					{
						chosen = candidate;
						break;
					}
			}
			if (!chosen)
			{
				logAi->warn("LLM task %s: no available hero matched recruitment choices in town %d", task.taskId, task.townId);
				reportImportant("招募英雄无候选: town " + std::to_string(task.townId));
				return false;
			}
			// Native RecruitHeroBehavior skips towns that have both a visiting and
			// a garrison hero: swapGarrisonHero would only exchange them and the
			// visiting slot would still be occupied. Do the same instead of
			// letting RecruitHero throw the generic "town is occupied" error.
			if (town->getVisitingHero() && town->getGarrisonHero())
			{
				logAi->warn("LLM task %s: town %d has both visiting and garrison heroes; cannot recruit there",
					task.taskId, task.townId);
				reportImportant("招募英雄城镇被占用: town " + std::to_string(task.townId) +
					" has both visiting and garrison heroes");
				return false;
			}
			goal = sptr(RecruitHero(town, chosen));
			break;
		}

		case ELlmTaskType::BUILD_TOWN:
		{
			const CGTownInstance * town = nullptr;
			for (const CGTownInstance * candidate : cc->getTownsInfo())
			{
				if (candidate && candidate->id.getNum() == task.townId)
				{
					town = candidate;
					break;
				}
			}

			if (!town)
			{
				logAi->warn("LLM task %s: town %d not owned", task.taskId, task.townId);
				return false;
			}

			const BuildingID building(static_cast<si32>(task.targetId));
			const EBuildingState buildState = cc->canBuildStructure(town, building);
			if (buildState != EBuildingState::ALLOWED)
			{
				const char * stateName = "UNKNOWN";
				switch (buildState)
				{
					case EBuildingState::HAVE_CAPITAL: stateName = "HAVE_CAPITAL"; break;
					case EBuildingState::NO_WATER: stateName = "NO_WATER"; break;
					case EBuildingState::FORBIDDEN: stateName = "FORBIDDEN"; break;
					case EBuildingState::ADD_MAGES_GUILD: stateName = "ADD_MAGES_GUILD"; break;
					case EBuildingState::ALREADY_PRESENT: stateName = "ALREADY_PRESENT"; break;
					case EBuildingState::CANT_BUILD_TODAY: stateName = "CANT_BUILD_TODAY"; break;
					case EBuildingState::NO_RESOURCES: stateName = "NO_RESOURCES"; break;
					case EBuildingState::ALLOWED: stateName = "ALLOWED"; break;
					case EBuildingState::PREREQUIRES: stateName = "PREREQUIRES"; break;
					case EBuildingState::MISSING_BASE: stateName = "MISSING_BASE"; break;
					case EBuildingState::BUILDING_ERROR: stateName = "BUILDING_ERROR"; break;
					case EBuildingState::TOWN_NOT_OWNED: stateName = "TOWN_NOT_OWNED"; break;
				}
				logAi->warn("LLM task %s: cannot build building %d in town %d: %s",
					task.taskId, task.targetId, task.townId, stateName);
				reportImportant("无法建造建筑: town " + std::to_string(task.townId) +
					" building " + std::to_string(task.targetId) + " state=" + stateName);
				return false;
			}
			goal = sptr(BuildThis(building, town));
			break;
		}

		case ELlmTaskType::RECRUIT_CREATURE:
		{
			const CGTownInstance * town = nullptr;
			for (const CGTownInstance * candidate : cc->getTownsInfo())
			{
				if (candidate && candidate->id.getNum() == task.townId)
				{
					town = candidate;
					break;
				}
			}

			if (!town)
			{
				logAi->warn("LLM task %s: town %d not owned", task.taskId, task.townId);
				return false;
			}

			BuyArmy buyArmy(town, 100);
			buyArmy.objid = task.targetId;
			goal = sptr(buyArmy);
			break;
		}
	}

	if (!goal)
	{
		logAi->warn("LLM task %s: no goal produced for type %s",
			task.taskId, LlmTaskSchema::taskTypeToString(task.taskType));
		return false;
	}

	bool executed = false;
	try
	{
		executed = executeTask(taskptr(*goal));
	}
	catch (const std::exception & e)
	{
		logAi->error("LLM_TASK %s: exception while executing %s: %s",
			task.taskId, LlmTaskSchema::taskTypeToString(task.taskType), e.what());
		return false;
	}
	catch (...)
	{
		logAi->error("LLM_TASK %s: unknown non-standard exception while executing %s",
			task.taskId, LlmTaskSchema::taskTypeToString(task.taskType));
		return false;
	}

	if (executed && task.taskType == ELlmTaskType::LEARN_SPELL)
	{
		const CGHeroInstance * learner = nullptr;
		for (const CGHeroInstance * candidate : cc->getHeroesInfo())
			if (candidate && candidate->id.getNum() == task.heroId)
			{
				learner = candidate;
				break;
			}
		const CGTownInstance * town = nullptr;
		for (const CGTownInstance * candidate : cc->getTownsInfo())
			if (candidate && candidate->id.getNum() == task.townId)
			{
				town = candidate;
				break;
			}
		if (!learner || !town || learner->getVisitedTown() != town)
		{
			logAi->warn("LLM_TASK %s: learn_spell hero %d did not enter town %d", task.taskId.c_str(), task.heroId, task.townId);
			executed = false;
		}
		else if (!learner->hasSpellbook())
		{
			if (town->mageGuildLevel() <= 0)
			{
				logAi->warn("LLM_TASK %s: town %d has no mage guild for spellbook purchase", task.taskId.c_str(), task.townId);
				executed = false;
			}
			else if (cc->getResourceAmount(EGameResID::GOLD) < GameConstants::SPELLBOOK_GOLD_COST)
			{
				logAi->warn("LLM_TASK %s: not enough gold (%d) for spellbook (%d)",
					task.taskId.c_str(), cc->getResourceAmount(EGameResID::GOLD), GameConstants::SPELLBOOK_GOLD_COST);
				executed = false;
			}
			else
			{
				cc->buyArtifact(learner, ArtifactID::SPELLBOOK);
				logAi->info("LLM_TASK %s: bought spellbook for hero %d via original buyArtifact", task.taskId.c_str(), task.heroId);
				if (!learner->hasSpellbook())
				{
					logAi->warn("LLM_TASK %s: spellbook purchase did not apply for hero %d", task.taskId.c_str(), task.heroId);
					executed = false;
				}
			}
		}
	}

	if (executed && task.taskType == ELlmTaskType::TRANSFER_SCROLL)
	{
		executed = transferTargetScroll(task.taskId, task.heroId, task.targetId, task.spellId);
	}

	// A lost hero or a catastrophic army loss is an important report. Do not
	// dereference the old hero pointer: after a lost battle it may be gone.
	const CGHeroInstance * heroAfter = nullptr;
	for (const CGHeroInstance * candidate : cc->getHeroesInfo())
	{
		if (candidate && candidate->id.getNum() == task.heroId)
		{
			heroAfter = candidate;
			break;
		}
	}

	if (!heroAfter)
	{
		reportImportant("战败风险: hero " + std::to_string(task.heroId) + " was lost");
		logAi->error("LLM_TASK %s: hero %d is gone after task", task.taskId, task.heroId);
		return false;
	}

	const uint64_t armyStrengthAfter = heroAfter->getArmyStrength();
	if (armyStrengthBefore > 0 && static_cast<double>(armyStrengthAfter) < static_cast<double>(armyStrengthBefore) * 0.2)
		reportImportant("战败风险: hero " + std::to_string(task.heroId) + " lost more than 80% of army strength");

	const auto missingResources = buildAnalyzer ? buildAnalyzer->getMissingResourcesNow() : TResources();
	std::set<int> visibleAfter;
	for (const CGObjectInstance * object : cc->getAllVisitableObjs())
		if (object)
			visibleAfter.insert(object->id.getNum());

	for (const int objectId : visibleAfter)
	{
		if (visibleBefore.count(objectId))
			continue;
		const CGObjectInstance * object = cc->getObjInstance(ObjectInstanceID(objectId));
		const std::string reason = describeImportantObject(*cc, playerID, object, missingResources);
		if (!reason.empty())
		{
			reportImportant(reason);
			break;
		}
	}

	updateCriticalCouncilEvents();

	// Report the outcome with the before/after delta: a task that "succeeded" but
	// left the hero on the same tile means the plan was not actually carried out,
	// which is exactly the failure mode that must be visible in the log.
	const int3 posAfter = heroAfter->visitablePos();
	const int64_t mpAfter = static_cast<int64_t>(heroAfter->movementPointsRemaining());
	logAi->info("LLM_TASK %s: %s hero=%d to=(%d,%d,%d) moved=%d tiles mp %lld->%lld army %lld->%lld",
		task.taskId, executed ? "done" : "failed", task.heroId,
		posAfter.x, posAfter.y, posAfter.z,
		posAfter.dist2d(posBefore),
		static_cast<long long>(mpBefore), static_cast<long long>(mpAfter),
		static_cast<long long>(armyStrengthBefore), static_cast<long long>(armyStrengthAfter));

	return executed;
}
TaskPlanItem::TaskPlanItem(const TSubgoal & task)
	: affectedObjects(task->asTask()->getAffectedObjects())
	, task(task)
{
}

Goals::TTaskVec TaskPlan::getTasks() const
{
	Goals::TTaskVec result;

	for(auto & item : tasks)
	{
		result.push_back(taskptr(*item.task));
	}

	vstd::removeDuplicates(result);

	return result;
}

void TaskPlan::mergeAndFilter(const TSubgoal & task)
{
	TGoalVec blockers;

	if (task->asTask()->priority <= 0)
		return;

	for(auto & item : tasks)
	{
		for(auto objid : item.affectedObjects)
		{
			if(task == item.task || task->asTask()->isObjectAffected(objid) || (task->asTask()->getHero() != nullptr && task->asTask()->getHero() == item.task->asTask()->getHero()))
			{
				if(item.task->asTask()->priority >= task->asTask()->priority)
					return;

				blockers.push_back(item.task);
				break;
			}
		}
	}

	vstd::erase_if(tasks, [&](const TaskPlanItem & item)
		{
			return vstd::contains(blockers, item.task);
		});

	tasks.emplace_back(task);
}

Goals::TTask Nullkiller::choseBestTask(Goals::TGoalVec & tasks) const
{
	if(tasks.empty())
	{
		return taskptr(Invalid());
	}

	for(const TSubgoal & task : tasks)
	{
		if(task->asTask()->priority <= 0)
			task->asTask()->priority = priorityEvaluator->evaluate(task);
	}

	auto bestTask = *vstd::maxElementByFun(tasks, [](const Goals::TSubgoal& task) -> float
		{
			return task->asTask()->priority;
		});

	return taskptr(*bestTask);
}

Goals::TTaskVec Nullkiller::buildPlanAndFilter(TGoalVec & tasks, int priorityTier) const
{
	TaskPlan taskPlan;

	tbb::parallel_for(
		tbb::blocked_range<size_t>(0, tasks.size()),
		[this, &tasks, priorityTier](const tbb::blocked_range<size_t> & r)
		{
			const auto evaluator = this->priorityEvaluators->acquire();
			for(size_t i = r.begin(); i != r.end(); i++)
			{
				const auto & task = tasks[i];
				if(task->asTask()->priority <= 0 || priorityTier != PriorityEvaluator::PriorityTier::BUILDINGS)
					task->asTask()->priority = evaluator->evaluate(task, priorityTier);
			}
		}
	);

	boost::range::sort(
		tasks,
		[](const TSubgoal & g1, const TSubgoal & g2) -> bool
		{
			return g2->asTask()->priority < g1->asTask()->priority;
		}
	);

	for(const TSubgoal & task : tasks)
	{
		taskPlan.mergeAndFilter(task);
	}

	return taskPlan.getTasks();
}

void Nullkiller::decompose(Goals::TGoalVec & results, const Goals::TSubgoal& behavior, int decompositionMaxDepth) const
{
	makingTurnInterruption.interruptionPoint();
	logAi->debug("Decomposing behavior %s", behavior->toString());
	const auto start = std::chrono::high_resolution_clock::now();
	decomposer->decompose(results, behavior, decompositionMaxDepth);

	makingTurnInterruption.interruptionPoint();
	logAi->debug("Decomposing behavior %s done in %ld", behavior->toString(), timeElapsed(start));
}

void Nullkiller::resetState()
{
	std::unique_lock lockGuard(aiStateMutex);

	lockedResources = TResources();
	scanDepth = ScanDepth::MAIN_FULL;
	lockedHeroes.clear();
	dangerHitMap->resetHitmap();
	useHeroChain = true;
	objectClusterizer->reset();

	if(!baseGraph && isObjectGraphAllowed())
	{
		baseGraph = std::make_unique<ObjectGraph>();
		baseGraph->updateGraph(this);
	}
}

void Nullkiller::invalidatePathfinderData()
{
	pathfinderInvalidated = true;
}

void Nullkiller::updateState()
{
	const auto start = std::chrono::high_resolution_clock::now();
	auto startMethod = start;
	std::map<std::string, uint64_t> methodToElapsedMs = {};
	logAi->trace("PERFORMANCE: NK2 AI updateState started");

	makingTurnInterruption.interruptionPoint();
	std::unique_lock lockGuard(aiStateMutex);

	activeHero = nullptr;
	setTargetObject(-1);
	decomposer->reset();

	buildAnalyzer->update();
	methodToElapsedMs.emplace("buildAnalyzer->update", timeElapsed(startMethod));

	if(!pathfinderInvalidated && dangerHitMap->isHitMapUpToDate() && dangerHitMap->isTileOwnersUpToDate())
		logAi->trace("Skipping full state regeneration - up to date");
	else
	{
		startMethod = std::chrono::high_resolution_clock::now();
		memory->removeInvisibleOrDeletedObjects(*cc);
		methodToElapsedMs.emplace("memory->removeInvisibleOrDeletedObjects(*cc)", timeElapsed(startMethod));
		startMethod = std::chrono::high_resolution_clock::now();
		dangerHitMap->updateHitMap();
		methodToElapsedMs.emplace("dangerHitMap->updateHitMap()", timeElapsed(startMethod));
		startMethod = std::chrono::high_resolution_clock::now();
		dangerHitMap->calculateTileOwners();
		methodToElapsedMs.emplace("dangerHitMap->calculateTileOwners()", timeElapsed(startMethod));

		startMethod = std::chrono::high_resolution_clock::now();
		makingTurnInterruption.interruptionPoint();
		heroManager->update();
		methodToElapsedMs.emplace("heroManager->update()", timeElapsed(startMethod));

		logAi->trace("Updating paths");
		PathfinderSettings cfg;
		cfg.useHeroChain = useHeroChain;
		cfg.allowBypassObjects = true;

		if(scanDepth == ScanDepth::SMALL || isObjectGraphAllowed())
			cfg.mainTurnDistanceLimit = settings->getMainHeroTurnDistanceLimit();
		if(scanDepth != ScanDepth::ALL_FULL || isObjectGraphAllowed())
			cfg.scoutTurnDistanceLimit = settings->getScoutHeroTurnDistanceLimit();

		makingTurnInterruption.interruptionPoint();
		startMethod = std::chrono::high_resolution_clock::now();
		const auto heroes = getHeroesForPathfinding();
		methodToElapsedMs.emplace("getHeroesForPathfinding()", timeElapsed(startMethod));
		startMethod = std::chrono::high_resolution_clock::now();
		pathfinder->updatePaths(heroes, cfg);
		methodToElapsedMs.emplace("pathfinder->updatePaths(heroes, cfg)", timeElapsed(startMethod));

		if(isObjectGraphAllowed())
		{
			startMethod = std::chrono::high_resolution_clock::now();
			pathfinder->updateGraphs(
				heroes,
				scanDepth == ScanDepth::SMALL ? PathfinderSettings::MaxTurnDistanceLimit : 10, // TODO: Mircea: Move to constant
				scanDepth == ScanDepth::ALL_FULL ? PathfinderSettings::MaxTurnDistanceLimit : 3); // TODO: Mircea: Move to constant
			methodToElapsedMs.emplace("pathfinder->updateGraphs", timeElapsed(startMethod));
		}

		makingTurnInterruption.interruptionPoint();
		startMethod = std::chrono::high_resolution_clock::now();
		objectClusterizer->clusterize();
		methodToElapsedMs.emplace("objectClusterizer->clusterize()", timeElapsed(startMethod));
		pathfinderInvalidated = false;
	}

	startMethod = std::chrono::high_resolution_clock::now();
	armyManager->update();
	methodToElapsedMs.emplace("armyManager->update()", timeElapsed(startMethod));

	if(const auto timeElapsedMs = timeElapsed(start); timeElapsedMs > 250)
	{
		logAi->warn("PERFORMANCE: NK2 updateState took %ld ms", timeElapsedMs);

#if NK2AI_TRACE_LEVEL >= 1
		for(const auto & [name, elapsedMs] : methodToElapsedMs)
		{
			if(elapsedMs > 25)
				logAi->warn("PERFORMANCE: NK2 updateState %s took %ld ms", name, elapsedMs);
		}
#endif
	}
	else
	{
		logAi->info("PERFORMANCE: NK2 updateState took %ld ms", timeElapsedMs);
	}
}

bool Nullkiller::isHeroLocked(const CGHeroInstance * hero) const
{
	return getHeroLockedReason(hero) != HeroLockedReason::NOT_LOCKED;
}

bool Nullkiller::arePathHeroesLocked(const AIPath & path) const
{
	if(getHeroLockedReason(path.targetHero) == HeroLockedReason::STARTUP)
	{
#if NK2AI_TRACE_LEVEL >= 1
		logAi->trace("Hero %s is locked by STARTUP. Discarding %s", path.targetHero->getObjectName(), path.toString());
#endif
		return true;
	}

	for(const auto & node : path.nodes)
	{
		auto lockReason = getHeroLockedReason(node.targetHero);

		if(lockReason != HeroLockedReason::NOT_LOCKED)
		{
#if NK2AI_TRACE_LEVEL >= 1
			logAi->trace("Hero %s is locked by %d. Discarding %s", path.targetHero->getObjectName(), (int)lockReason,  path.toString());
#endif
			return true;
		}
	}

	return false;
}

HeroLockedReason Nullkiller::getHeroLockedReason(const CGHeroInstance * hero) const
{
	const auto found = lockedHeroes.find(hero);
	return found != lockedHeroes.end() ? found->second : HeroLockedReason::NOT_LOCKED;
}

void Nullkiller::makeTurn()
{
	std::lock_guard<std::mutex> sharedStorageLock(AISharedStorage::locker);
	pathfinderTurnStorageMisses.store(0);
	const int MAX_DEPTH = 10;
	resetState();
	Goals::TGoalVec tasks;
	tracePlayerStatus(true);
	pendingImportantReport.clear();
	pendingImportantTaskId.clear();
	pendingCouncilReconvene = false;
	updateCriticalCouncilEvents();
	int llmPlanRequests = 0;
	int extraImportantCalls = 0;

	for(int pass = 1; pass <= settings->getMaxPass() && cc->getPlayerStatus(playerID) == EPlayerStatus::INGAME; pass++)
	{
		if (pathfinderTurnStorageMisses.load() != 0)
		{
			logAi->warn("Nullkiller::makeTurn AINodeStorage had %d nodeAllocationFailures in previous pass", pathfinderTurnStorageMisses.load());
			pathfinderTurnStorageMisses.store(0);
		}

		if (!updateStateAndExecutePriorityPass(tasks, pass))
			return;

		tasks.clear();

		// ---- LLM lord branch ------------------------------------------------
		// When the lord is driving this turn, the native behaviour loop below is
		// skipped entirely: the top-level goal generation is replaced by the task
		// batch the agent approved. A failed plan never falls through to the
		// original logic - see acquireLlmTasks() and the user's "no silent
		// downgrade" rule - the pass simply ends and the lord retries next turn.
		if (isLlmLordActive())
		{
			const bool hasNormalPlanLeft = llmPlanRequests < 2;
			const bool hasImportantReport = !pendingImportantReport.empty();
			if (!hasNormalPlanLeft && !hasImportantReport)
				return;

			bool planReady = false;
			if (hasImportantReport)
			{
				if (!hasNormalPlanLeft)
				{
					if (extraImportantCalls >= 2)
					{
						logAi->warn("LLM_LORD: important report extra-call limit reached; ending the turn");
						pendingImportantReport.clear();
						pendingImportantTaskId.clear();
						return;
					}
					++extraImportantCalls;
				}
				else
				{
					// A report that arrives while a normal planning opportunity remains
					// consumes that opportunity instead of adding an extra call.
					++llmPlanRequests;
				}

				const std::string reason = pendingImportantReport;
				const std::string stoppedTaskId = pendingImportantTaskId;
				const bool reconveneCouncil = pendingCouncilReconvene;
				pendingImportantReport.clear();
				pendingImportantTaskId.clear();
				pendingCouncilReconvene = false;

				const int turn = cc->getDate(Date::DAY);
				const int week = cc->getDate(Date::WEEK);
				const int dayOfWeek = cc->getDate(Date::DAY_OF_WEEK);
				logAi->info("LLM_LORD: requesting important-event replan (turn=%d, reason=%s)", turn, reason.c_str());
				LlmStateExporter exporter(cc.get());
				LlmLordTurnResult result = llmLord->replanAfterStop(stoppedTaskId, reason,
					exporter.exportSnapshot(turn, turn, week, dayOfWeek), turn, turn, reconveneCouncil);
				if (result.validationRejected)
					reportFatalErrorAndTerminate("LLM replan was rejected by validation: " + result.error);
				if (result.fatal)
					reportFatalErrorAndTerminate("LLM replan failed: " + result.error);
				if (!result.tasked)
				{
					logAi->error("LLM_LORD: FAILED to obtain an important-event replan on day %d; native AI is NOT used. Reason: %s",
						turn, result.error.c_str());
					llmTurnFailed = true;
					return;
				}
				llmTurnFailed = false;
				if (llmLord)
					llmLord->clearTaskFailures();
				pendingLlmTasks = std::move(result.tasks);
				planReady = true;
			}
			else
			{
				++llmPlanRequests;
				planReady = acquireLlmTasks();
			}

			if (!planReady)
			{
				// The lord is active but produced no usable plan: end this turn. Never
				// re-ask the model in another pass and never fall through to native AI.
				return;
			}

			bool anyExecuted = false;
			for (const LlmTask & task : pendingLlmTasks)
			{
				if (cc->getPlayerStatus(playerID) != EPlayerStatus::INGAME)
					return;

				if (executeLlmTask(task))
					anyExecuted = true;
				else if (llmLord)
				{
					const std::string detail = lastLlmTaskFailureDetail.empty()
						? "execution failed" : lastLlmTaskFailureDetail;
					llmLord->recordTaskFailure("task " + task.taskId + " (" +
						LlmTaskSchema::taskTypeToString(task.taskType) + ") " + detail);
				}
			}
			pendingLlmTasks.clear();

			// An important event may have been reported by a hero while the batch ran.
			// Handle it before deciding whether the turn is over.
			if (!pendingImportantReport.empty())
				continue;

			// Every task was rejected at execution time. That is a lord problem too:
			// report it rather than letting the native AI take over silently.
			if (!anyExecuted)
			{
				if (llmPlanRequests < 2)
				{
					logAi->warn("LLM_LORD: no lord task could be executed on day %d; retrying with remaining normal planning opportunity",
						cc->getDate(Date::DAY));
					continue;
				}
				logAi->error("LLM_LORD: no lord task could be executed on day %d; the native AI is NOT used",
					cc->getDate(Date::DAY));
				llmTurnFailed = true;
				return;
			}

			// The model gets one more normal planning opportunity this turn, but only
			// when a hero can still act. Otherwise end the turn immediately.
			bool anyHeroCanMove = false;
			for (const CGHeroInstance * hero : cc->getHeroesInfo())
			{
				if (hero && hero->movementPointsRemaining() > 0)
				{
					anyHeroCanMove = true;
					break;
				}
			}

			if (llmPlanRequests < 2 && anyHeroCanMove)
				continue;
			return;
		}

		decompose(tasks, sptr(CaptureObjectsBehavior()), 1);
		decompose(tasks, sptr(ClusterBehavior()), MAX_DEPTH);
		decompose(tasks, sptr(DefenceBehavior()), MAX_DEPTH);
		decompose(tasks, sptr(GatherArmyBehavior()), MAX_DEPTH);
		// decompose(tasks, sptr(StayAtTownBehavior()), MAX_DEPTH);

		if(!isOpenMap())
			decompose(tasks, sptr(ExplorationBehavior()), MAX_DEPTH);

		TTaskVec selectedTasks;
		int prioOfTask = 0;
		for(int prio = PriorityEvaluator::PriorityTier::INSTAKILL; prio <= PriorityEvaluator::PriorityTier::MAX_PRIORITY_TIER; ++prio)
		{
			prioOfTask = prio;
			selectedTasks = buildPlanAndFilter(tasks, prio);
			if (!selectedTasks.empty() || settings->isUseFuzzy())
			{
				// Activate for deep debugging, otherwise too noisy even for trace level 2
// #if NK2AI_TRACE_LEVEL >= 2
// 				for(auto t : tasks)
// 				{
// 					logAi->info("task of prio %d: %s, prio: %f", prio, t->toString(), t->asTask()->priority);
// 				}
// 				for(auto t : selectedTasks)
// 				{
// 					logAi->info("selected task of prio %d: %s, prio: %f", prio, t->toString(), t->priority);
// 				}
// #endif
				break;
			}
		}

		boost::range::sort(selectedTasks, [](const TTask& a, const TTask& b)
		{
			return a->priority > b->priority;
		});

		if(selectedTasks.empty())
		{
			selectedTasks.push_back(taskptr(Goals::Invalid()));
		}

		bool hasAnySuccess = false;
		for(const auto& selectedTask : selectedTasks)
		{
			if(cc->getPlayerStatus(playerID) != EPlayerStatus::INGAME)
				return;

			if(!areAffectedObjectsPresent(selectedTask))
			{
				logAi->debug("Affected object not found. Canceling task.");
				continue;
			}

			std::string taskDescription = selectedTask->toString();
			HeroRole heroRole = getTaskRole(selectedTask);

			if(heroRole != HeroRole::MAIN || selectedTask->getHeroExchangeCount() <= 1)
				useHeroChain = false;

			// TODO: Mircea: AI suffers from lack of capability, no point to activate SMALL, to test more before deleting the code entirely
			// old-todo: better to check turn distance here instead of priority
			// if((heroRole != HeroRole::MAIN || selectedTask->priority < SMALL_SCAN_MIN_PRIORITY)
			// 	&& scanDepth == ScanDepth::MAIN_FULL)
			// {
			// 	useHeroChain = false;
			// 	scanDepth = ScanDepth::SMALL;
			//
			// 	logAi->trace(
			// 		"Goal %s has low priority %f so decreasing scan depth to gain performance.",
			// 		taskDescription,
			// 		selectedTask->priority);
			// }

			if((settings->isUseFuzzy() && selectedTask->priority < MIN_PRIORITY) || (!settings->isUseFuzzy() && selectedTask->priority <= 0))
			{
				auto heroes = cc->getHeroesInfo();
				const auto hasMp = vstd::contains_if(heroes, [](const CGHeroInstance * h) -> bool
					{
						return h->movementPointsRemaining() > 100;
					});

				if(hasMp && scanDepth != ScanDepth::ALL_FULL)
				{
					logAi->info(
						"Pass %d: Heroes can still move but goal %s has too low priority %f. Increasing to ScanDepth::ALL_FULL",
						pass,
						taskDescription,
						selectedTask->priority);

					scanDepth = ScanDepth::ALL_FULL;
					useHeroChain = false;
					hasAnySuccess = true;
					break;
				}

				logAi->trace("Pass %d: Goal %s has too low priority. It is not worth doing it.", pass, taskDescription);
				continue;
			}

			logAi->info("Pass %d: Performing task (prioOfTask %d) %s with prio: %d", pass, prioOfTask, selectedTask->toString(), selectedTask->priority);

			if(HeroPtr heroPtr(selectedTask->getHero(), cc.get()); selectedTask->getHero() && !heroPtr.isVerified(false))
			{
				logAi->error("Nullkiller::makeTurn Skipping pass due to unverified hero: %s", heroPtr.nameOrDefault());
			}
			else
			{
				if(!executeTask(selectedTask))
				{
					if(hasAnySuccess)
						break;
					return;
				}
				hasAnySuccess = true;
			}
		}

		hasAnySuccess |= ResourceTrader::trade(*buildAnalyzer, *cc, getFreeResources());
		if(!hasAnySuccess)
		{
			logAi->trace("Nothing was done this turn pass. Ending turn.");
			tracePlayerStatus(false);
			return;
		}

		for(const auto * heroInfo : cc->getHeroesInfo())
			AIGateway::pickBestArtifacts(cc, heroInfo);

		if(pass == settings->getMaxPass())
			logAi->warn("MaxPass reached. Terminating AI turn.");
	}
}

bool Nullkiller::updateStateAndExecutePriorityPass(Goals::TGoalVec & tempResults, const int passIndex)
{
	updateState();

	// The lord owns strategy: recruit/buy/build priority passes must not run
	// behind its back. Running them here used up the once-per-turn building
	// limit and resources before the LLM plan arrived, so the LLM's own
	// build_town/recruit_creature tasks failed with "Cannot build a given
	// structure!" / CANT_BUILD_TODAY.
	if (llmLord)
		llmLord->updateActivation();
	if (isLlmLordActive())
	{
		logAi->debug("LLM_LORD: native priority pass (recruit/buy/build) skipped; LLM controls strategy");
		return true;
	}

	Goals::TTask bestPrioPassTask = taskptr(Goals::Invalid());
	for(int i = 1; i <= settings->getMaxPriorityPass() && cc->getPlayerStatus(playerID) == EPlayerStatus::INGAME; i++)
	{
		tempResults.clear();

		// TODO: Mircea: Should merge recruiting from DefenseBehavior
		decompose(tempResults, sptr(RecruitHeroBehavior()), 1);
		// TODO: Mircea: Should merge recruiting from DefenseBehavior
		decompose(tempResults, sptr(BuyArmyBehavior()), 1);
		decompose(tempResults, sptr(BuildingBehavior()), 1);

		bestPrioPassTask = choseBestTask(tempResults);

		if(bestPrioPassTask->priority > 0)
		{
			logAi->info("Pass %d: priorityPass %d: Performing task %s with prio: %d", passIndex, i, bestPrioPassTask->toString(), bestPrioPassTask->priority);

			const bool isRecruitHeroGoal = dynamic_cast<RecruitHero*>(bestPrioPassTask.get()) != nullptr;
			HeroPtr heroPtr(bestPrioPassTask->getHero(), cc.get());
			if(!isRecruitHeroGoal && bestPrioPassTask->getHero() && !heroPtr.isVerified(false))
			{
				logAi->error("Nullkiller::updateStateAndExecutePriorityPass Skipping priorityPass due to unverified hero: %s", heroPtr.nameOrDefault());
			}
			else if(!executeTask(bestPrioPassTask))
			{
				logAi->warn("Task failed to execute");
				return false;
			}

			updateState();
		}
		else
		{
			break;
		}

		if(i == settings->getMaxPriorityPass())
		{
			logAi->warn("MaxPriorityPass reached. Terminating priorityPass loop.");
		}
	}

	// Mode A can detect a human during this native pass; let the LLM branch take
	// over on this pass instead of waiting for the next one.
	if (llmLord)
		llmLord->updateActivation();
	return true;
}

bool Nullkiller::areAffectedObjectsPresent(const Goals::TTask & task) const
{
	auto affectedObjs = task->getAffectedObjects();

	for(auto oid : affectedObjs)
	{
		if(!cc->getObj(oid, false))
			return false;
	}

	return true;
}

HeroRole Nullkiller::getTaskRole(const Goals::TTask & task) const
{
	HeroPtr heroPtr(task->getHero(), cc.get());
	HeroRole heroRole = HeroRole::MAIN;

	if(heroPtr.isVerified())
		heroRole = heroManager->getHeroRoleOrDefault(heroPtr);

	return heroRole;
}

bool Nullkiller::executeTask(const Goals::TTask & task) const
{
	auto start = std::chrono::high_resolution_clock::now();
	std::string taskDescr = task->toString();

	makingTurnInterruption.interruptionPoint();
	logAi->debug("Trying to realize %s (value %2.3f)", taskDescr, task->priority);

	try
	{
		task->accept(aiGw);
		logAi->trace("Task %s completed in %lld", taskDescr, timeElapsed(start));
	}
	catch(goalFulfilledException &)
	{
		logAi->trace("Task %s completed in %lld", taskDescr, timeElapsed(start));
	}
	catch(cannotFulfillGoalException & e)
	{
		const std::string message = e.what();
		if (message.find("Hero was lost") != std::string::npos)
		{
			// A hero dying is a normal consequence of a risky battle, not an AI
			// infrastructure error. The task still fails visibly as a warning
			// and the executor continues with the remaining tasks.
			logAi->warn("Subgoal stopped because its hero was lost: %s", taskDescr);
			logAi->warn("The error message was: %s", message);
		}
		else
		{
			logAi->error("Failed to realize subgoal of type %s, I will stop.", taskDescr);
			logAi->error("The error message was: %s", message);
		}
		return false;
	}

	return true;
}

TResources Nullkiller::getFreeResources() const
{
	auto freeRes = cc->getResourceAmount() - lockedResources;
	freeRes.positive();
	return freeRes;
}

void Nullkiller::lockResources(const TResources & res)
{
	lockedResources += res;
}

std::shared_ptr<const CPathsInfo> Nullkiller::getPathsInfo(const CGHeroInstance * h) const
{
	return pathfinderCache->getPathsInfo(h);
}

void Nullkiller::invalidatePaths()
{
	pathfinderCache->invalidatePaths();
}

void Nullkiller::tracePlayerStatus(bool beginning) const
{
#if NK2AI_TRACE_LEVEL >= 1
	float totalHeroesStrength = 0;
	int totalTownsLevel = 0;
	for (const auto *heroInfo : cc->getHeroesInfo())
	{
		totalHeroesStrength += heroInfo->getTotalStrength();
	}
	for (const auto *townInfo : cc->getTownsInfo())
	{
		totalTownsLevel += townInfo->getTownLevel();
	}

	const auto *firstWord = beginning ? "Beginning:" : "End:";
	logAi->info("%s totalHeroesStrength: %f, totalTownsLevel: %d, resources: %s", firstWord, totalHeroesStrength, totalTownsLevel, cc->getResourceAmount().toString());
#endif
}

std::map<const CGHeroInstance *, HeroRole> Nullkiller::getHeroesForPathfinding() const
{
	std::map<const CGHeroInstance *, HeroRole> activeHeroes;
	for(auto hero : cc->getHeroesInfo())
	{
		if(getHeroLockedReason(hero) == HeroLockedReason::DEFENCE)
			continue;

		activeHeroes[hero] = heroManager->getHeroRoleOrDefaultInefficient(hero);
	}
	return activeHeroes;
}

}
