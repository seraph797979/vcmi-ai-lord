/*
* Nullkiller.h, part of VCMI engine
*
* Authors: listed in file AUTHORS in main folder
*
* License: GNU General Public License v2.0 or later
* Full text of license available in license.txt file, in main folder
*
*/
#pragma once

#include "PriorityEvaluator.h"
#include "FuzzyHelper.h"
#include "Settings.h"
#include "AIMemory.h"
#include "DeepDecomposer.h"
#include "../Analyzers/DangerHitMapAnalyzer.h"
#include "../Analyzers/BuildAnalyzer.h"
#include "../Analyzers/ArmyManager.h"
#include "../Analyzers/HeroManager.h"
#include "../Analyzers/ObjectClusterizer.h"
#include "../Helpers/ArmyFormation.h"
#include "../LlmLord/LlmLordController.h"
#include "../../../lib/json/JsonNode.h"

#include "../../../lib/ConditionalWait.h"

VCMI_LIB_NAMESPACE_BEGIN

class PathfinderCache;

VCMI_LIB_NAMESPACE_END

namespace NK2AI
{

const float MIN_PRIORITY = 0.01f;
const float SMALL_SCAN_MIN_PRIORITY = 0.4f;

enum class HeroLockedReason
{
	NOT_LOCKED = 0,

	STARTUP = 1,

	DEFENCE = 2,

	HERO_CHAIN = 3
};

enum class ScanDepth
{
	MAIN_FULL = 0,

	SMALL = 1,

	ALL_FULL = 2
};

struct TaskPlanItem
{
	std::vector<ObjectInstanceID> affectedObjects;
	Goals::TSubgoal task;

	TaskPlanItem(const Goals::TSubgoal& goal);
};

class TaskPlan
{
private:
	std::vector<TaskPlanItem> tasks;

public:
	Goals::TTaskVec getTasks() const;
	void mergeAndFilter(const Goals::TSubgoal& task);
};

class Nullkiller
{
private:
	const CGHeroInstance * activeHero;
	int3 targetTile;
	ObjectInstanceID targetObject;
	std::map<const CGHeroInstance *, HeroLockedReason> lockedHeroes;
	std::unique_ptr<PathfinderCache> pathfinderCache;
	ScanDepth scanDepth;
	TResources lockedResources;
	bool useHeroChain;
	bool openMap;
	bool useObjectGraph;
	bool pathfinderInvalidated;

public:
	static std::unique_ptr<ObjectGraph> baseGraph;

	std::unique_ptr<DangerHitMapAnalyzer> dangerHitMap;
	std::unique_ptr<BuildAnalyzer> buildAnalyzer;
	std::unique_ptr<ObjectClusterizer> objectClusterizer;
	std::unique_ptr<PriorityEvaluator> priorityEvaluator;
	std::unique_ptr<SharedPool<PriorityEvaluator>> priorityEvaluators;
	std::unique_ptr<AIPathfinder> pathfinder;
	std::atomic_int32_t pathfinderTurnStorageMisses;
	std::unique_ptr<HeroManager> heroManager;
	std::unique_ptr<ArmyManager> armyManager;
	std::unique_ptr<AIMemory> memory;
	std::unique_ptr<FuzzyHelper> dangerEvaluator;
	std::unique_ptr<DeepDecomposer> decomposer;
	std::unique_ptr<ArmyFormation> armyFormation;
	std::unique_ptr<Settings> settings;
	/// Same value as AIGateway->playerID
	PlayerColor playerID;
	AIGateway * aiGw;
	/// Same value as AIGateway->cc
	std::shared_ptr<CCallback> cc;
	std::mutex aiStateMutex;
	mutable ThreadInterruption makingTurnInterruption;
	/// LLM lord controller; null unless the player enabled the LLM lord in the lobby.
	/// Kept as a unique_ptr so the native AI path pays nothing when the feature is off.
	std::unique_ptr<LlmLordController> llmLord;
	/// Tasks the lord approved for this turn, consumed one by one by makeTurn().
	std::vector<LlmTask> pendingLlmTasks;

	Nullkiller();
	virtual ~Nullkiller();
	void init(const std::shared_ptr<CCallback> & cbInput, AIGateway * aiGwInput);
	virtual void makeTurn();
	bool updateStateAndExecutePriorityPass(Goals::TGoalVec& tempResults, int passIndex);
	bool isActive(const CGHeroInstance * hero) const { return activeHero == hero; }
	bool isHeroLocked(const CGHeroInstance * hero) const;
	HeroPtr getActiveHero() { return HeroPtr(activeHero, cc.get()); }
	HeroLockedReason getHeroLockedReason(const CGHeroInstance * hero) const;
	int3 getTargetTile() const { return targetTile; }
	ObjectInstanceID getTargetObject() const { return targetObject; }
	void setTargetObject(int objid) { targetObject = ObjectInstanceID(objid); }
	void setActive(const CGHeroInstance * hero, int3 tile) { activeHero = hero; targetTile = tile; }
	void lockHero(const CGHeroInstance * hero, HeroLockedReason lockReason) { lockedHeroes[hero] = lockReason; }
	void unlockHero(const CGHeroInstance * hero) { lockedHeroes.erase(hero); }
	bool arePathHeroesLocked(const AIPath & path) const;
	TResources getFreeResources() const;
	int32_t getFreeGold() const { return getFreeResources()[EGameResID::GOLD]; }
	void lockResources(const TResources & res);
	const TResources & getLockedResources() const { return lockedResources; }
	ScanDepth getScanDepth() const { return scanDepth; }
	bool isOpenMap() const { return openMap; }
	bool isObjectGraphAllowed() const { return useObjectGraph; }
	void invalidatePathfinderData();
	std::shared_ptr<const CPathsInfo> getPathsInfo(const CGHeroInstance * h) const;
	void invalidatePaths();
	std::map<const CGHeroInstance *, HeroRole> getHeroesForPathfinding() const;
	/// True when the LLM lord is driving this player's turn. When false, the
	/// native behaviour loop runs unchanged.
	bool isLlmLordActive() const;
	/// Public refresh hook for multi-node native chains after a node move.
	void updateStateForChain();

private:
	void resetState();
	JsonNode buildLlmExploreTargets();
	/// Pulls this turn's task batch from the agent. Returns false when no usable
	/// batch was produced; the caller must then stop instead of running the native
	/// behaviour loop (silent downgrade is not allowed - the player switched the
	/// lord on, so a broken model has to be visible).
	bool acquireLlmTasks();
	/// True when the last acquireLlmTasks() call failed to obtain a plan.
	bool llmTurnFailed = false;
	/// Last failure text, used only to avoid repeating the same full error line.
	std::string lastLlmFailureReason;
	/// Specific reason the last executeLlmTask() failed, reported on the next plan.
	std::string lastLlmTaskFailureDetail;
	/// Important event reported by a hero during task execution. These reports
	/// are allowed beyond the normal two planning calls of a turn.
	std::string pendingImportantReport;
	std::string pendingImportantTaskId;
	/// Critical events that affect the whole alliance: two towns lost in one
	/// day, the strongest hero defeated, or the initial main town lost.
	bool pendingCouncilReconvene = false;
	int criticalEventDay = -1;
	int initialMainTownId = -1;
	int knownStrongestHeroId = -1;
	std::set<int> knownTownIds;
	std::set<int> lostTownIdsToday;
	bool twoTownLossReportedToday = false;
	bool initialMainTownLossReported = false;
	void updateCriticalCouncilEvents();
	/// Converts and runs one approved lord task. Returns false when the task could
	/// not be carried out, leaving the caller free to run native logic instead.
	bool executeLlmTask(const LlmTask & task);
	void updateState();
	void decompose(Goals::TGoalVec & results, const Goals::TSubgoal& behavior, int decompositionMaxDepth) const;
	Goals::TTask choseBestTask(Goals::TGoalVec & tasks) const;
	Goals::TTaskVec buildPlanAndFilter(Goals::TGoalVec & tasks, int priorityTier) const;
	bool executeTask(const Goals::TTask & task) const;
	bool areAffectedObjectsPresent(const Goals::TTask & task) const;
	HeroRole getTaskRole(const Goals::TTask & task) const;
	void tracePlayerStatus(bool beginning) const;
};

}
