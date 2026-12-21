/*
 * LlmTaskSchema.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "LlmTaskSchema.h"

#include "../../../lib/json/JsonNode.h"

VCMI_LIB_NAMESPACE_BEGIN

namespace
{
	const std::vector<std::pair<ELlmTaskType, std::string>> TASK_TYPE_NAMES =
	{
		{ ELlmTaskType::EXPLORE,          "explore"          },
		{ ELlmTaskType::EXPLORE_AND_GATHER, "explore_and_gather" },
		{ ELlmTaskType::MOVE_AND_HOLD,    "move_and_hold"    },
		{ ELlmTaskType::CAPTURE_MINE,     "capture_mine"     },
		{ ELlmTaskType::BUILD_TOWN,       "build_town"       },
		{ ELlmTaskType::RECRUIT_CREATURE, "recruit_creature" },
		{ ELlmTaskType::RETREAT_TO_TOWN,  "retreat_to_town"  },
		{ ELlmTaskType::VISIT_OBJECT,     "visit_object"     },
		{ ELlmTaskType::RECRUIT_HERO,     "recruit_hero"     },
		{ ELlmTaskType::TEACH_SPELL,      "teach_spell"      },
		{ ELlmTaskType::LEARN_SPELL,      "learn_spell"      },
		{ ELlmTaskType::TRANSFER_SCROLL,  "transfer_scroll"  },
		{ ELlmTaskType::DEFEND_TOWN,      "defend_town"      },
		{ ELlmTaskType::GATHER_ARMY,      "gather_army"      },
		{ ELlmTaskType::UPGRADE_CREATURES,"upgrade_creatures" },
	};

	const std::vector<std::pair<ELlmStopCondition, std::string>> STOP_CONDITION_NAMES =
	{
		{ ELlmStopCondition::REACH_TARGET,         "reach_target"         },
		{ ELlmStopCondition::MOVE_POINTS_EXHAUSTED, "move_points_exhausted" },
		{ ELlmStopCondition::SPOT_STRONG_ENEMY,    "spot_strong_enemy"    },
		{ ELlmStopCondition::DISCOVER_TOWN,        "discover_town"        },
		{ ELlmStopCondition::BLOCKED_TERRAIN,      "blocked_terrain"      },
	};

	const std::vector<std::pair<ELlmOnStop, std::string>> ON_STOP_NAMES =
	{
		{ ELlmOnStop::PAUSE_AND_REPORT, "pause_and_report" },
		{ ELlmOnStop::LOCAL_FALLBACK,   "local_fallback"   },
		{ ELlmOnStop::RETREAT_TO_TOWN,  "retreat_to_town"  },
	};

	/// Tasks that act on a town / object need no coordinates; the rest do.
	bool requiresCoordinates(ELlmTaskType type)
	{
		switch (type)
		{
			case ELlmTaskType::BUILD_TOWN:
			case ELlmTaskType::RECRUIT_CREATURE:
			case ELlmTaskType::EXPLORE:
			case ELlmTaskType::EXPLORE_AND_GATHER:
			case ELlmTaskType::RECRUIT_HERO:
			case ELlmTaskType::TEACH_SPELL:
			case ELlmTaskType::LEARN_SPELL:
			case ELlmTaskType::TRANSFER_SCROLL:
			case ELlmTaskType::DEFEND_TOWN:
			case ELlmTaskType::GATHER_ARMY:
			case ELlmTaskType::UPGRADE_CREATURES:
			case ELlmTaskType::RETREAT_TO_TOWN:
				return false;
			default:
				return true;
		}
	}
}

std::string LlmTaskSchema::taskTypeToString(ELlmTaskType type)
{
	for (const auto & [value, name] : TASK_TYPE_NAMES)
		if (value == type)
			return name;
	return "unknown";
}

std::optional<ELlmTaskType> LlmTaskSchema::taskTypeFromString(const std::string & value)
{
	for (const auto & [enumValue, name] : TASK_TYPE_NAMES)
		if (name == value)
			return enumValue;
	return std::nullopt;
}

std::string LlmTaskSchema::stopConditionToString(ELlmStopCondition cond)
{
	for (const auto & [value, name] : STOP_CONDITION_NAMES)
		if (value == cond)
			return name;
	return "unknown";
}

std::optional<ELlmStopCondition> LlmTaskSchema::stopConditionFromString(const std::string & value)
{
	for (const auto & [enumValue, name] : STOP_CONDITION_NAMES)
		if (name == value)
			return enumValue;
	return std::nullopt;
}

std::string LlmTaskSchema::onStopToString(ELlmOnStop value)
{
	for (const auto & [enumValue, name] : ON_STOP_NAMES)
		if (enumValue == value)
			return name;
	return "unknown";
}

std::optional<ELlmOnStop> LlmTaskSchema::onStopFromString(const std::string & value)
{
	for (const auto & [enumValue, name] : ON_STOP_NAMES)
		if (name == value)
			return enumValue;
	return std::nullopt;
}

bool LlmTaskSchema::parseTask(const JsonNode & node, LlmTask & out, std::string & error)
{
	if (!node.isStruct())
	{
		error = "task entry is not an object";
		return false;
	}

	if (!node["taskId"].isString() || node["taskId"].String().empty())
	{
		error = "missing or empty 'taskId'";
		return false;
	}
	out.taskId = node["taskId"].String();

	if (!node["heroId"].isNumber())
	{
		error = "missing numeric 'heroId'";
		return false;
	}
	out.heroId = static_cast<int>(node["heroId"].Integer());

	if (!node["taskType"].isString())
	{
		error = "missing string 'taskType'";
		return false;
	}
	const auto parsedType = taskTypeFromString(node["taskType"].String());
	if (!parsedType)
	{
		error = "unknown taskType '" + node["taskType"].String() + "'";
		return false;
	}
	out.taskType = *parsedType;

	if (requiresCoordinates(out.taskType))
	{
		if (!node["targetX"].isNumber() || !node["targetY"].isNumber())
		{
			error = "taskType '" + taskTypeToString(out.taskType) + "' requires numeric 'targetX' and 'targetY'";
			return false;
		}
		out.targetX = static_cast<int>(node["targetX"].Integer());
		out.targetY = static_cast<int>(node["targetY"].Integer());
		out.targetZ = node["targetZ"].isNumber() ? static_cast<int>(node["targetZ"].Integer()) : 0;
	}
	else if (out.taskType == ELlmTaskType::EXPLORE && node["targetX"].isNumber() && node["targetY"].isNumber())
	{
		out.targetX = static_cast<int>(node["targetX"].Integer());
		out.targetY = static_cast<int>(node["targetY"].Integer());
		out.targetZ = node["targetZ"].isNumber() ? static_cast<int>(node["targetZ"].Integer()) : 0;
	}

	if (node["reserveMovement"].isNumber())
		out.reserveMovement = static_cast<int>(node["reserveMovement"].Integer());

	out.stopConditions.clear();
	if (node["stopConditions"].isVector())
	{
		for (const JsonNode & condNode : node["stopConditions"].Vector())
		{
			if (!condNode.isString())
			{
				error = "'stopConditions' must contain only strings";
				return false;
			}
			const auto parsed = stopConditionFromString(condNode.String());
			if (!parsed)
			{
				error = "unknown stopCondition '" + condNode.String() + "'";
				return false;
			}
			out.stopConditions.push_back(*parsed);
		}
	}
	else if (!node["stopConditions"].isNull())
	{
		error = "'stopConditions' must be an array";
		return false;
	}

	if (!node["onStop"].isNull())
	{
		if (!node["onStop"].isString())
		{
			error = "'onStop' must be a string";
			return false;
		}
		const auto parsed = onStopFromString(node["onStop"].String());
		if (!parsed)
		{
			error = "unknown onStop '" + node["onStop"].String() + "'";
			return false;
		}
		out.onStop = *parsed;
	}

	if (node["townId"].isNumber())
		out.townId = static_cast<int>(node["townId"].Integer());

	if (node["targetId"].isNumber())
		out.targetId = static_cast<int>(node["targetId"].Integer());

	if (node["spellId"].isNumber())
		out.spellId = static_cast<int>(node["spellId"].Integer());

	if (node["allowBattles"].isBool())
		out.allowBattles = node["allowBattles"].Bool();

	if (node["choices"].isVector())
	{
		for (const JsonNode & choiceNode : node["choices"].Vector())
		{
			if (!choiceNode.isStruct())
			{
				error = "'choices' entries must be objects";
				return false;
			}
			LlmHeroChoice choice;
			if (choiceNode["need"].isString())
				choice.need = choiceNode["need"].String();
			if (choiceNode["heroName"].isString())
				choice.heroName = choiceNode["heroName"].String();
			if (choiceNode["classType"].isString())
				choice.classType = choiceNode["classType"].String();
			if (choiceNode["resourceType"].isString())
				choice.resourceType = choiceNode["resourceType"].String();
			if (choiceNode["factionId"].isNumber())
				choice.factionId = static_cast<int>(choiceNode["factionId"].Integer());
			if (choiceNode["requiredSkillId"].isNumber())
				choice.requiredSkillId = static_cast<int>(choiceNode["requiredSkillId"].Integer());
			if (choiceNode["requiredSpellId"].isNumber())
				choice.requiredSpellId = static_cast<int>(choiceNode["requiredSpellId"].Integer());
			out.heroChoices.push_back(choice);
		}
	}
	else if (!node["choices"].isNull())
	{
		error = "'choices' must be an array";
		return false;
	}

	if (node["options"].isVector())
	{
		for (const JsonNode & optionNode : node["options"].Vector())
		{
			if (!optionNode.isStruct())
			{
				error = "'options' entries must be objects";
				return false;
			}
			LlmTaskOption option;
			if (optionNode["action"].isString())
				option.action = optionNode["action"].String();
			if (optionNode["targetId"].isNumber())
				option.targetId = static_cast<int>(optionNode["targetId"].Integer());
			if (optionNode["townId"].isNumber())
				option.townId = static_cast<int>(optionNode["townId"].Integer());
			if (optionNode["allowBattles"].isBool())
				option.allowBattles = optionNode["allowBattles"].Bool();
			else
				option.allowBattles = out.allowBattles;
			out.options.push_back(option);
		}
	}
	else if (!node["options"].isNull())
	{
		error = "'options' must be an array";
		return false;
	}

	return true;
}

LlmTaskValidation LlmTaskSchema::validateBatch(const JsonNode & tasksNode, int mapWidth, int mapHeight, int mapLevels, std::vector<LlmTask> & out)
{
	LlmTaskValidation result;
	out.clear();

	if (tasksNode.isNull())
	{
		result.errorCode = "SCHEMA_MISSING_TASKS";
		result.errorMessage = "agent response has no 'tasks' array";
		return result;
	}

	if (!tasksNode.isVector())
	{
		result.errorCode = "SCHEMA_TASKS_NOT_ARRAY";
		result.errorMessage = "'tasks' must be an array";
		return result;
	}

	const auto & entries = tasksNode.Vector();

	std::set<std::string> seenTaskIds;

	for (size_t i = 0; i < entries.size(); ++i)
	{
		LlmTask task;
		std::string parseError;
		if (!parseTask(entries[i], task, parseError))
		{
			result.errorCode = "SCHEMA_INVALID_TASK";
			result.errorMessage = "task[" + std::to_string(i) + "]: " + parseError;
			result.failingTaskIndex = static_cast<int>(i);
			return result;
		}

		if (seenTaskIds.count(task.taskId) != 0)
		{
			result.errorCode = "SCHEMA_DUPLICATE_TASK_ID";
			result.errorMessage = "duplicate taskId '" + task.taskId + "'";
			result.failingTaskIndex = static_cast<int>(i);
			return result;
		}
		seenTaskIds.insert(task.taskId);

		// Coordinate bounds: reject anything outside the map instead of silently
		// letting the pathfinder fail later with a less actionable message.
		if (requiresCoordinates(task.taskType) ||
			(task.taskType == ELlmTaskType::EXPLORE && task.targetX >= 0 && task.targetY >= 0))
		{
			if (task.targetX < 0 || task.targetX >= mapWidth ||
				task.targetY < 0 || task.targetY >= mapHeight ||
				task.targetZ < 0 || task.targetZ >= mapLevels)
			{
				result.errorCode = "SCHEMA_COORDINATE_OUT_OF_BOUNDS";
				result.errorMessage = "task '" + task.taskId + "': target (" +
					std::to_string(task.targetX) + ", " + std::to_string(task.targetY) + ", " +
					std::to_string(task.targetZ) + ") is outside the map bounds " +
					std::to_string(mapWidth) + "x" + std::to_string(mapHeight) + "x" + std::to_string(mapLevels);
				result.failingTaskIndex = static_cast<int>(i);
				return result;
			}
		}

		if ((task.taskType == ELlmTaskType::BUILD_TOWN || task.taskType == ELlmTaskType::RECRUIT_CREATURE) && task.targetId < 0)
		{
			result.errorCode = "SCHEMA_MISSING_TARGET";
			result.errorMessage = "task '" + task.taskId + "': " +
				(task.taskType == ELlmTaskType::BUILD_TOWN ? "build_town" : "recruit_creature") +
				" requires 'targetId' set to the " +
				(task.taskType == ELlmTaskType::BUILD_TOWN ? "building id" : "creature id");
			result.failingTaskIndex = static_cast<int>(i);
			return result;
		}

		out.push_back(task);
	}

	result.ok = true;
	return result;
}

VCMI_LIB_NAMESPACE_END
