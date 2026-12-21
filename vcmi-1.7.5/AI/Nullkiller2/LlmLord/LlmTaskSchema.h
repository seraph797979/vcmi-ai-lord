/*
 * LlmTaskSchema.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

#include <optional>

VCMI_LIB_NAMESPACE_BEGIN

class JsonNode;

/// Task types the lord agent may issue (requirements §5.1).
enum class ELlmTaskType : int
{
	EXPLORE = 0,        // move toward an unexplored target
	EXPLORE_AND_GATHER, // delegate exploration + safe capture to native behaviors
	MOVE_AND_HOLD,      // move to a tile and wait there
	CAPTURE_MINE,       // take a mine / resource producing object
	BUILD_TOWN,         // construct a building in a town
	RECRUIT_CREATURE,   // buy creatures in a town
	RETREAT_TO_TOWN,    // pull back to the nearest owned town
	VISIT_OBJECT,       // visit a map object (windmill, treasure, etc.)
	RECRUIT_HERO,       // hire a hero from a town tavern by ordered criteria
	TEACH_SPELL,        // move student to teacher so Scholar can exchange spells
	LEARN_SPELL,        // move hero to a town with a mage guild
	TRANSFER_SCROLL,    // transfer artifacts between two heroes that can exchange
	DEFEND_TOWN,        // move hero to defend an owned town
	GATHER_ARMY,        // execute the native gather-army helper
	UPGRADE_CREATURES,  // execute the native army-upgrade helper
};

/// One ordered recruitment preference supplied by the lord.
struct LlmHeroChoice
{
	std::string need;
	std::string heroName;
	std::string classType;
	std::string resourceType;
	int factionId = -1;
	int requiredSkillId = -1;
	int requiredSpellId = -1;
};

/// Breakpoint conditions that pause execution and report back to the agent (§8.2).
enum class ELlmStopCondition : int
{
	REACH_TARGET = 0,
	MOVE_POINTS_EXHAUSTED,
	SPOT_STRONG_ENEMY,
	DISCOVER_TOWN,
	BLOCKED_TERRAIN,
};

/// What to do once a stop condition fires (requirements §5.1).
enum class ELlmOnStop : int
{
	PAUSE_AND_REPORT = 0,
	LOCAL_FALLBACK,
	RETREAT_TO_TOWN,
};

/// One pre-approved per-hero alternative/option for an ordered directive.
struct LlmTaskOption
{
	std::string action;
	int targetId = -1;
	int townId = -1;
	bool allowBattles = true;
};

/// One structured task from the agent to the executor.
struct LlmTask
{
	std::string taskId;
	int heroId = -1;
	ELlmTaskType taskType = ELlmTaskType::EXPLORE;
	int targetX = -1;
	int targetY = -1;
	int targetZ = 0;
	int reserveMovement = 0;
	std::vector<ELlmStopCondition> stopConditions;
	ELlmOnStop onStop = ELlmOnStop::PAUSE_AND_REPORT;
	/// Optional extra payload.
	/// BUILD_TOWN / RECRUIT_CREATURE: `townId` is the acting town, `targetId` is
	/// the building or creature to build/buy.
	int townId = -1;
	int targetId = -1;
	int spellId = -1;
	bool allowBattles = true;
	/// RECRUIT_HERO: ordered choices; the executor tries them in order.
	std::vector<LlmHeroChoice> heroChoices;
	/// EXPLORE_AND_GATHER: ordered pre-approved alternatives for this hero.
	std::vector<LlmTaskOption> options;
};

/// Result of validating a task batch, with a normalized error code the agent can act on.
struct LlmTaskValidation
{
	bool ok = false;
	/// Machine readable code, e.g. "SCHEMA_MISSING_FIELD", "GUARD_NO_TOWN".
	std::string errorCode;
	/// Human readable detail, appended to the LLM context so it can replan.
	std::string errorMessage;
	/// Index of the offending task within the submitted batch, -1 if batch level.
	int failingTaskIndex = -1;
};

/// Parses and validates the `tasks` array returned by the agent.
///
/// Validation here covers schema only (enum values, required fields, coordinate
/// bounds). State based constraints (exile, resources, movement points, building
/// requirements) live in LlmLordGuard; engine level legality is checked when the
/// goal is actually handed to the pathfinder.
class LlmTaskSchema
{
public:
	/// Parses one task node. Returns false and fills `error` when the node is malformed.
	static bool parseTask(const JsonNode & node, LlmTask & out, std::string & error);

	/// Parses and schema-validates a whole batch.
	/// `mapWidth`/`mapHeight`/`mapLevels` are used for coordinate bounds checking.
	static LlmTaskValidation validateBatch(const JsonNode & tasksNode, int mapWidth, int mapHeight, int mapLevels, std::vector<LlmTask> & out);

	static std::string taskTypeToString(ELlmTaskType type);
	static std::optional<ELlmTaskType> taskTypeFromString(const std::string & value);

	static std::string stopConditionToString(ELlmStopCondition cond);
	static std::optional<ELlmStopCondition> stopConditionFromString(const std::string & value);

	static std::string onStopToString(ELlmOnStop value);
	static std::optional<ELlmOnStop> onStopFromString(const std::string & value);
};

VCMI_LIB_NAMESPACE_END
