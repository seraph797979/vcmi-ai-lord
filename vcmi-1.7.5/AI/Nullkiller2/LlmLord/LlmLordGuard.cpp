/*
 * LlmLordGuard.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "LlmLordGuard.h"

#include "../../../lib/callback/CCallback.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/mapObjects/CGTownInstance.h"
#include "../../../lib/constants/EntityIdentifiers.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/LogicalExpression.h"
#include "../../../lib/entities/ResourceTypeHandler.h"

VCMI_LIB_NAMESPACE_BEGIN

LlmLordGuard::LlmLordGuard(const CCallback * callback, PlayerColor player)
	: callback(callback)
	, player(player)
{
}

LlmTaskValidation LlmLordGuard::reject(const std::string & code, const std::string & message, int taskIndex) const
{
	LlmTaskValidation result;
	result.ok = false;
	result.errorCode = code;
	result.errorMessage = message;
	result.failingTaskIndex = taskIndex;
	return result;
}

bool LlmLordGuard::isExiled() const
{
	if (!callback)
		return true;

	try
	{
		return callback->howManyTowns() == 0;
	}
	catch (const std::exception &)
	{
		// Without reliable state we must assume the worst and stay passive-safe:
		// treating it as exiled forbids offensive tasks, never the reverse.
		return true;
	}
}

const CGHeroInstance * LlmLordGuard::findOwnedHero(int heroId) const
{
	if (!callback || heroId < 0)
		return nullptr;

	for (const CGHeroInstance * hero : callback->getHeroesInfo())
	{
		if (hero && hero->id.getNum() == heroId)
			return hero;
	}
	return nullptr;
}

const CGTownInstance * LlmLordGuard::findOwnedTown(int townId) const
{
	if (!callback || townId < 0)
		return nullptr;

	for (const CGTownInstance * town : callback->getTownsInfo())
	{
		if (town && town->id.getNum() == townId)
			return town;
	}
	return nullptr;
}

int LlmLordGuard::heroMovementPoints(int heroId) const
{
	const CGHeroInstance * hero = findOwnedHero(heroId);
	if (!hero)
		return -1;
	return static_cast<int>(hero->movementPointsRemaining());
}

LlmTaskValidation LlmLordGuard::validateTask(const LlmTask & task) const
{
	// ---- hero ownership ----------------------------------------------------
	// The agent must only drive heroes of this player, otherwise one bot could
	// steer another bot's (or the human's) units, breaking §9 isolation.
	const CGHeroInstance * hero = findOwnedHero(task.heroId);
	if (!hero)
	{
		return reject("GUARD_HERO_NOT_OWNED",
			"hero " + std::to_string(task.heroId) + " does not belong to you or does not exist");
	}

	// ---- exile state -------------------------------------------------------
	// Without a town the only legal goal is to search for and seize one;
	// holding position or retreating to a town is meaningless (requirements §4.4).
	if (isExiled())
	{
		if (task.taskType == ELlmTaskType::MOVE_AND_HOLD)
		{
			return reject("GUARD_EXILED_NO_HOLD",
				"you own no town, so holding position is forbidden; search for and capture a town instead");
		}
		if (task.taskType == ELlmTaskType::RETREAT_TO_TOWN)
		{
			return reject("GUARD_EXILED_NO_RETREAT",
				"you own no town, so retreating to a town is impossible; capture a town instead");
		}
	}

	// ---- LLM control tasks that only need the owning hero ------------------
	if (task.taskType == ELlmTaskType::TEACH_SPELL || task.taskType == ELlmTaskType::TRANSFER_SCROLL
		|| task.taskType == ELlmTaskType::LEARN_SPELL || task.taskType == ELlmTaskType::DEFEND_TOWN
		|| task.taskType == ELlmTaskType::GATHER_ARMY || task.taskType == ELlmTaskType::UPGRADE_CREATURES
		|| task.taskType == ELlmTaskType::EXPLORE_AND_GATHER)
	{
		if (task.taskType == ELlmTaskType::TEACH_SPELL || task.taskType == ELlmTaskType::TRANSFER_SCROLL)
		{
			if (task.targetId < 0)
				return reject("GUARD_TARGET_HERO_REQUIRED", "task requires targetId set to another owned hero id");
		}
		if (task.taskType == ELlmTaskType::LEARN_SPELL || task.taskType == ELlmTaskType::DEFEND_TOWN
			|| task.taskType == ELlmTaskType::UPGRADE_CREATURES)
		{
			if (task.townId < 0)
				return reject("GUARD_TOWN_REQUIRED", "task requires townId");
		}
		LlmTaskValidation ok;
		ok.ok = true;
		return ok;
	}

	// ---- hero recruitment ---------------------------------------------------
	if (task.taskType == ELlmTaskType::RECRUIT_HERO)
	{
		const CGTownInstance * town = findOwnedTown(task.townId);
		if (!town)
		{
			return reject("GUARD_TOWN_NOT_OWNED",
				"town " + std::to_string(task.townId) + " does not belong to you or does not exist");
		}
		if (task.heroChoices.empty() && task.targetId < 0)
		{
			return reject("GUARD_RECRUIT_HERO_NO_CHOICE",
				"recruit_hero requires a non-empty choices array");
		}
		LlmTaskValidation ok;
		ok.ok = true;
		return ok;
	}

	// ---- town based tasks --------------------------------------------------
	// For these the task carries a townId field, not a map coordinate.
	if (task.taskType == ELlmTaskType::BUILD_TOWN || task.taskType == ELlmTaskType::RECRUIT_CREATURE)
	{
		if (task.targetId < 0)
		{
			return reject(task.taskType == ELlmTaskType::BUILD_TOWN ? "GUARD_BUILD_NO_TARGET" : "GUARD_RECRUIT_NO_TARGET",
				std::string("taskType '") + LlmTaskSchema::taskTypeToString(task.taskType) +
				"' requires 'targetId' set to the " +
				(task.taskType == ELlmTaskType::BUILD_TOWN ? "building id" : "creature id"));
		}

		const CGTownInstance * town = findOwnedTown(task.townId);
		if (!town)
		{
			return reject("GUARD_TOWN_NOT_OWNED",
				"town " + std::to_string(task.townId) + " does not belong to you or does not exist");
		}

		if (task.taskType == ELlmTaskType::RECRUIT_CREATURE)
		{
			const CreatureID creature(task.targetId);
			bool offered = false;
			for (const auto & entry : town->creatures)
			{
				if (std::find(entry.second.begin(), entry.second.end(), creature) != entry.second.end())
				{
					offered = true;
					break;
				}
			}
			if (!offered)
			{
				return reject("GUARD_CREATURE_NOT_AVAILABLE",
					"creature " + std::to_string(task.targetId) + " can not be recruited in town " +
					std::to_string(task.townId));
			}
		}

		if (task.taskType == ELlmTaskType::BUILD_TOWN)
		{
			const BuildingID building(static_cast<si32>(task.targetId));

			if (town->getTown()->buildings.count(building) == 0)
			{
				return reject("GUARD_UNKNOWN_BUILDING",
					"building " + std::to_string(task.targetId) + " does not exist in town " +
					std::to_string(task.townId));
			}

			if (town->hasBuilt(building))
			{
				return reject("GUARD_ALREADY_BUILT",
					"building " + std::to_string(task.targetId) + " is already built in town " + std::to_string(task.townId));
			}

			// Prerequisites: the engine models them as a logical expression over
			// already-built buildings. Evaluating it here lets us reject an
			// impossible build with an actionable reason instead of letting the
			// server silently swallow the request.
			const auto requirements = town->genBuildingRequirements(building);
			if (!requirements.test([town](const BuildingID & required) { return town->hasBuilt(required); }))
			{
				return reject("GUARD_BUILD_PREREQ_MISSING",
					"building " + std::to_string(task.targetId) + " is missing prerequisites in town " +
					std::to_string(task.townId));
			}

			// Resources: report the concrete shortfall so the agent can pick a
			// cheaper building this turn rather than retrying blindly.
			const ResourceSet cost = town->getBuildingCost(building);
			const ResourceSet available = callback->getResourceAmount();
			for (const GameResID resId : LIBRARY->resourceTypeHandler->getAllObjects())
			{
				if (cost[resId] > available[resId])
				{
					return reject("GUARD_RESOURCES_INSUFFICIENT",
						"building " + std::to_string(task.targetId) + " needs " +
						std::to_string(cost[resId]) + " " +
						LIBRARY->resourceTypeHandler->getByIndex(resId)->getJsonKey() + " but only " +
						std::to_string(available[resId]) + " is available");
				}
			}
		}
	}

	// ---- movement points ---------------------------------------------------
	// Having 0 MP left is a normal per-turn execution condition, not an invalid
	// plan. The executor will fail or no-op the task and report it via
	// lastTaskFailures. Rejecting the whole plan here forced a fatal error when
	// the model innocently included e.g. move_and_hold for a spent hero.

	// ---- reserve movement sanity -------------------------------------------
	if (task.reserveMovement < 0)
	{
		return reject("GUARD_INVALID_RESERVE", "reserveMovement must not be negative");
	}

	LlmTaskValidation okResult;
	okResult.ok = true;
	return okResult;
}

VCMI_LIB_NAMESPACE_END
