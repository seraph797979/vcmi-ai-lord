/*
 * LlmStateExporter.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "LlmStateExporter.h"

#include "../../../lib/callback/CCallback.h"
#include "../../../lib/CPlayerState.h"
#include "../../../lib/mapObjects/CGHeroInstance.h"
#include "../../../lib/mapObjects/CGTownInstance.h"
#include "../../../lib/entities/building/CBuilding.h"
#include "../../../lib/CCreatureHandler.h"
#include "../../../lib/CSkillHandler.h"
#include "../../../lib/entities/hero/CHero.h"
#include "../../../lib/entities/hero/CHeroClass.h"
#include "../../../lib/bonuses/Limiters.h"
#include "../../../lib/IGameSettings.h"
#include "../../../lib/constants/EntityIdentifiers.h"
#include "../../../lib/constants/Enumerations.h"
#include "../../../lib/GameLibrary.h"
#include "../../../lib/StartInfo.h"
#include "../../../lib/entities/ResourceTypeHandler.h"
#include "../../../lib/json/JsonNode.h"
#include "../../../lib/spells/CSpellHandler.h"

VCMI_LIB_NAMESPACE_BEGIN

LlmStateExporter::LlmStateExporter(const CCallback * callback)
	: callback(callback)
{
}

JsonNode LlmStateExporter::exportPlayerResources() const
{
	JsonNode node;
	node.Struct();

	if (!callback)
		return node;

	const ResourceSet resources = callback->getResourceAmount();
	for (const GameResID resId : LIBRARY->resourceTypeHandler->getAllObjects())
		node[LIBRARY->resourceTypeHandler->getByIndex(resId)->getJsonKey()].Integer() = resources[resId];

	return node;
}

JsonNode LlmStateExporter::exportTowns() const
{
	JsonNode node;
	node.Vector();

	if (!callback)
		return node;

	auto resourcesToJson = [](const ResourceSet & resources)
	{
		JsonNode result;
		result.Struct();
		for (const GameResID resId : LIBRARY->resourceTypeHandler->getAllObjects())
			result[LIBRARY->resourceTypeHandler->getByIndex(resId)->getJsonKey()].Integer() = resources[resId];
		return result;
	};

	// getTownsInfo() returns only our own towns: ownership is enforced by the
	// callback, so no fog question arises here.
	for (const CGTownInstance * town : callback->getTownsInfo())
	{
		if (!town)
			continue;

		JsonNode entry;
		entry["id"].Integer() = town->id.getNum();
		entry["x"].Integer() = town->visitablePos().x;
		entry["y"].Integer() = town->visitablePos().y;
		entry["z"].Integer() = town->visitablePos().z;
		entry["name"].String() = town->getNameTranslated();

		// `builtBuildings` is private; expose the strategic facts the lord needs:
		// whether a town hall and a fort exist, which drive income and defence.
		entry["hasFort"].Bool() = town->hasBuilt(BuildingID::FORT);
		entry["hasCapitol"].Bool() = town->hasBuilt(BuildingID::CAPITOL);
		entry["hasTownHall"].Bool() = town->hasBuilt(BuildingID::TOWN_HALL);
		entry["hasMarketplace"].Bool() = town->hasBuiltResourceMarketplace();
		entry["hasTavern"].Bool() = town->hasBuilt(BuildingID::TAVERN);
		entry["mageGuildLevel"].Integer() = town->mageGuildLevel();
		entry["visitingHeroId"].Integer() = town->getVisitingHero() ? town->getVisitingHero()->id.getNum() : -1;
		entry["garrisonHeroId"].Integer() = town->getGarrisonHero() ? town->getGarrisonHero()->id.getNum() : -1;

		const ResourceSet availableResources = callback->getResourceAmount();

		JsonNode availableHeroes;
		availableHeroes.Vector();
		for (const CGHeroInstance * hero : callback->getAvailableHeroes(town))
		{
			if (!hero || !hero->getHeroType())
				continue;
			const CHero * heroType = hero->getHeroType();
			const CHeroClass * heroClass = hero->getHeroClass();

			JsonNode h;
			h.Struct();
			h["id"].Integer() = hero->id.getNum();
			h["name"].String() = hero->getNameTranslated();
			h["classType"].String() = heroClass && heroClass->isMagicHero() ? "magic" : "might";
			h["className"].String() = heroClass ? heroClass->getNameTranslated() : "";
			h["factionId"].Integer() = hero->getFactionID().getNum();
			h["attack"].Integer() = hero->getPrimSkillLevel(PrimarySkill::ATTACK);
			h["defense"].Integer() = hero->getPrimSkillLevel(PrimarySkill::DEFENSE);
			h["power"].Integer() = hero->getPrimSkillLevel(PrimarySkill::SPELL_POWER);
			h["knowledge"].Integer() = hero->getPrimSkillLevel(PrimarySkill::KNOWLEDGE);
			h["mana"].Integer() = hero->mana;
			h["spellBook"].Bool() = heroType->haveSpellBook;

			JsonNode skills;
			skills.Vector();
			for (const auto & skillEntry : heroType->secSkillsInit)
			{
				if (skillEntry.second <= 0)
					continue;
				JsonNode skill;
				skill.Struct();
				skill["id"].Integer() = skillEntry.first.getNum();
				skill["level"].Integer() = skillEntry.second;
				if (const Skill * def = LIBRARY->skillh->getById(skillEntry.first))
					skill["name"].String() = def->getNameTranslated();
				skills.Vector().push_back(skill);
			}
			h["startingSkills"] = skills;

			JsonNode spells;
			spells.Vector();
			for (const SpellID & spellId : heroType->spells)
			{
				JsonNode spell;
				spell.Struct();
				spell["id"].Integer() = spellId.getNum();
				if (const spells::Spell * def = LIBRARY->spellh->getById(spellId))
					spell["name"].String() = def->getNameTranslated();
				spells.Vector().push_back(spell);
			}
			h["startingSpells"] = spells;

			JsonNode specialty;
			specialty.Struct();
			specialty["name"].String() = heroType->getSpecialtyNameTranslated();
			specialty["description"].String() = heroType->getSpecialtyDescriptionTranslated();
			specialty["kind"].String() = "other";
			specialty["targetId"].Integer() = -1;
			specialty["targetName"].String() = "";
			specialty["resourceType"].String() = "";
			specialty["value"].Integer() = 0;
			for (const auto & bonus : heroType->specialty)
			{
				if (!bonus)
					continue;

				if (bonus->type == BonusType::GENERATE_RESOURCE)
				{
					if (const ResourceType * res = LIBRARY->resourceTypeHandler->getByIndex(bonus->subtype.getNum()))
					{
						specialty["kind"].String() = "resource";
						specialty["resourceType"].String() = res->getJsonKey();
						specialty["targetId"].Integer() = bonus->subtype.getNum();
						specialty["targetName"].String() = res->getJsonKey();
						specialty["value"].Integer() = bonus->val;
						break;
					}
				}

				if (const auto * creatureLimiter = dynamic_cast<const CCreatureTypeLimiter *>(bonus->limiter.get()))
				{
					const CCreature * creature = creatureLimiter->creatureID.toCreature();
					if (creature)
					{
						specialty["kind"].String() = creature->warMachine != ArtifactID::NONE ? "war_machine" : "creature";
						specialty["targetId"].Integer() = creatureLimiter->creatureID.getNum();
						specialty["targetName"].String() = creature->getNameSingularTranslated();
						specialty["value"].Integer() = bonus->val;
						break;
					}
				}

				const bool spellSpecialtyType =
					bonus->type == BonusType::SPECIAL_SPELL_LEV ||
					bonus->type == BonusType::SPECIFIC_SPELL_DAMAGE ||
					bonus->type == BonusType::SPECIAL_PECULIAR_ENCHANT ||
					bonus->type == BonusType::SPECIFIC_SPELL_POWER ||
					bonus->type == BonusType::SPECIAL_ADD_VALUE_ENCHANT ||
					bonus->type == BonusType::SPECIAL_FIXED_VALUE_ENCHANT ||
					bonus->type == BonusType::SPECIFIC_SPELL_RANGE;
				if (spellSpecialtyType)
				{
					const SpellID spellId(bonus->subtype.getNum());
					if (const spells::Spell * spell = LIBRARY->spellh->getById(spellId))
					{
						specialty["kind"].String() = "spell";
						specialty["targetId"].Integer() = spellId.getNum();
						specialty["targetName"].String() = spell->getNameTranslated();
						specialty["value"].Integer() = bonus->val;
						break;
					}
				}

				if (bonus->targetSourceType == BonusSource::SECONDARY_SKILL)
				{
					specialty["kind"].String() = "skill";
					const std::string candidateName = heroType->getSpecialtyNameTranslated();
					for (size_t skillIndex = 0; skillIndex < LIBRARY->skillh->objects.size(); ++skillIndex)
					{
						const CSkill * skill = LIBRARY->skillh->objects[skillIndex].get();
						if (skill && skill->getNameTranslated() == candidateName)
						{
							specialty["targetId"].Integer() = static_cast<int>(skillIndex);
							specialty["targetName"].String() = skill->getNameTranslated();
							break;
						}
					}
					specialty["value"].Integer() = bonus->val;
					break;
				}
			}
			h["specialty"] = specialty;

			h["hireCost"].Integer() = GameConstants::HERO_GOLD_COST;
			h["canAfford"].Bool() = availableResources[EGameResID::GOLD] >= GameConstants::HERO_GOLD_COST;
			availableHeroes.Vector().push_back(h);
		}
		entry["availableHeroes"] = availableHeroes;

		JsonNode buildableBuildings;
		buildableBuildings.Vector();
		for (const auto & buildingEntry : town->getTown()->buildings)
		{
			const BuildingID buildingId = buildingEntry.first;
			const CBuilding * building = buildingEntry.second.get();
			if (!building || building->mode != CBuilding::BUILD_NORMAL || town->hasBuilt(buildingId))
				continue;

			const auto requirements = town->genBuildingRequirements(buildingId);
			if (!requirements.test([town](const BuildingID & required) { return town->hasBuilt(required); }))
				continue;

			const ResourceSet cost = town->getBuildingCost(buildingId);
			bool affordable = true;
			for (const GameResID resId : LIBRARY->resourceTypeHandler->getAllObjects())
			{
				if (cost[resId] > availableResources[resId])
				{
					affordable = false;
					break;
				}
			}

			JsonNode buildingNode;
			buildingNode.Struct();
			buildingNode["id"].Integer() = buildingId.getNum();
			buildingNode["name"].String() = building->getNameTranslated();
			const EBuildingState buildState = callback->canBuildStructure(town, buildingId);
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
			buildingNode["cost"] = resourcesToJson(cost);
			buildingNode["affordable"].Bool() = affordable;
			buildingNode["canBuildNow"].Bool() = buildState == EBuildingState::ALLOWED;
			buildingNode["buildState"].String() = stateName;
			buildableBuildings.Vector().push_back(buildingNode);
		}
		entry["buildableBuildings"] = buildableBuildings;

		JsonNode recruitableCreatures;
		recruitableCreatures.Vector();
		for (const auto & creatureEntry : town->creatures)
		{
			if (creatureEntry.second.empty())
				continue;
			const CreatureID creatureId = creatureEntry.second.back();
			const CCreature * creature = creatureId == CreatureID::NONE ? nullptr : creatureId.toCreature();
			if (!creature)
				continue;

			const ResourceSet cost = creature->getFullRecruitCost();
			bool affordable = true;
			for (const GameResID resId : LIBRARY->resourceTypeHandler->getAllObjects())
			{
				if (cost[resId] > availableResources[resId])
				{
					affordable = false;
					break;
				}
			}

			JsonNode creatureNode;
			creatureNode.Struct();
			creatureNode["id"].Integer() = creatureId.getNum();
			creatureNode["name"].String() = creature->getNameSingularTranslated();
			creatureNode["available"].Integer() = creatureEntry.first;
			creatureNode["cost"] = resourcesToJson(cost);
			creatureNode["affordable"].Bool() = affordable;
			recruitableCreatures.Vector().push_back(creatureNode);
		}
		entry["recruitableCreatures"] = recruitableCreatures;

		node.Vector().push_back(entry);
	}

	return node;
}

JsonNode LlmStateExporter::exportHeroes() const
{
	JsonNode node;
	node.Vector();

	if (!callback)
		return node;

	for (const CGHeroInstance * hero : callback->getHeroesInfo())
	{
		if (!hero)
			continue;

		JsonNode entry;
		entry["id"].Integer() = hero->id.getNum();
		entry["x"].Integer() = hero->visitablePos().x;
		entry["y"].Integer() = hero->visitablePos().y;
		entry["z"].Integer() = hero->visitablePos().z;
		entry["level"].Integer() = hero->level;
		entry["attack"].Integer() = hero->getPrimSkillLevel(PrimarySkill::ATTACK);
		entry["defense"].Integer() = hero->getPrimSkillLevel(PrimarySkill::DEFENSE);
		entry["power"].Integer() = hero->getPrimSkillLevel(PrimarySkill::SPELL_POWER);
		entry["knowledge"].Integer() = hero->getPrimSkillLevel(PrimarySkill::KNOWLEDGE);
		entry["movementPoints"].Integer() = static_cast<int64_t>(hero->movementPointsRemaining());
		entry["name"].String() = hero->getNameTranslated();
		node.Vector().push_back(entry);
	}

	return node;
}

JsonNode LlmStateExporter::exportVisibleObjects() const
{
	JsonNode node;
	node.Vector();

	if (!callback)
		return node;

	// getAllVisitableObjs() already filters through isVisible() for the callback's
	// own player, which is exactly the fog-filtered view we want to expose.
	for (const CGObjectInstance * obj : callback->getAllVisitableObjs())
	{
		if (!obj)
			continue;

		JsonNode entry;
		entry["id"].Integer() = obj->id.getNum();
		entry["type"].String() = obj->getObjectName();
		entry["x"].Integer() = obj->visitablePos().x;
		entry["y"].Integer() = obj->visitablePos().y;
		entry["z"].Integer() = obj->visitablePos().z;
		node.Vector().push_back(entry);
	}

	return node;
}

JsonNode LlmStateExporter::exportSnapshot(int turn, int day, int week, int dayOfWeek) const
{
	JsonNode node;
	node.Struct();

	if (callback && callback->getStartInfo())
		node["gameId"].String() = std::to_string(callback->getStartInfo()->startTime) + ":" + callback->getStartInfo()->mapname;

	node["turn"].Integer() = turn;
	node["day"].Integer() = day;
	node["week"].Integer() = week;
	node["dayOfWeek"].Integer() = dayOfWeek;

	if (!callback)
		return node;

	const auto mapSize = callback->getMapSize();
	node["mapWidth"].Integer() = mapSize.x;
	node["mapHeight"].Integer() = mapSize.y;
	node["mapLevels"].Integer() = mapSize.z;

	node["resources"] = exportPlayerResources();
	node["towns"] = exportTowns();
	node["heroes"] = exportHeroes();
	node["visibleObjects"] = exportVisibleObjects();
	node["allies"] = exportAllies();

	if (const auto playerId = callback->getPlayerID())
	{
		node["player"].String() = playerId->toString();
		node["exiled"].Bool() = callback->howManyTowns() == 0;
	}

	return node;
}

JsonNode LlmStateExporter::exportAllies() const
{
	JsonNode node;
	node.Vector();

	if (!callback)
		return node;

	const auto playerId = callback->getPlayerID();
	if (!playerId)
		return node;

	const TeamState * team = callback->getPlayerTeam(*playerId);
	if (!team)
		return node;

	for (const PlayerColor allyColor : team->players)
	{
		if (allyColor == *playerId)
			continue;

		const PlayerState * allyState = callback->getPlayerState(allyColor, false);
		if (!allyState || allyState->human)
			continue;

		JsonNode ally;
		ally.Struct();
		ally["player"].String() = allyColor.toString();

		JsonNode resources;
		resources.Struct();
		for (const GameResID resId : LIBRARY->resourceTypeHandler->getAllObjects())
			resources[LIBRARY->resourceTypeHandler->getByIndex(resId)->getJsonKey()].Integer() = allyState->resources[resId];
		ally["resources"] = resources;

		JsonNode heroes;
		heroes.Vector();
		for (const CGHeroInstance * hero : allyState->getHeroes())
		{
			if (!hero)
				continue;
			JsonNode entry;
			entry.Struct();
			entry["id"].Integer() = hero->id.getNum();
			entry["name"].String() = hero->getNameTranslated();
			entry["x"].Integer() = hero->visitablePos().x;
			entry["y"].Integer() = hero->visitablePos().y;
			entry["z"].Integer() = hero->visitablePos().z;
			entry["level"].Integer() = hero->level;
			entry["movementPoints"].Integer() = hero->movementPointsRemaining();
			entry["armyStrength"].Integer() = static_cast<si64>(hero->getArmyStrength());
			entry["totalStrength"].Integer() = static_cast<si64>(hero->getTotalStrength());
			heroes.Vector().push_back(entry);
		}
		ally["heroes"] = heroes;

		JsonNode towns;
		towns.Vector();
		for (const CGTownInstance * town : allyState->getTowns())
		{
			if (!town)
				continue;
			JsonNode entry;
			entry.Struct();
			entry["id"].Integer() = town->id.getNum();
			entry["name"].String() = town->getNameTranslated();
			entry["x"].Integer() = town->visitablePos().x;
			entry["y"].Integer() = town->visitablePos().y;
			entry["z"].Integer() = town->visitablePos().z;
			entry["hasFort"].Bool() = town->hasBuilt(BuildingID::FORT);
			entry["hasCapitol"].Bool() = town->hasBuilt(BuildingID::CAPITOL);
			towns.Vector().push_back(entry);
		}
		ally["towns"] = towns;

		node.Vector().push_back(ally);
	}

	return node;
}

JsonNode LlmStateExporter::exportCompactSnapshot(int turn, int day, int week, int dayOfWeek) const
{
	JsonNode node;
	node.Struct();

	if (callback && callback->getStartInfo())
		node["gameId"].String() = std::to_string(callback->getStartInfo()->startTime) + ":" + callback->getStartInfo()->mapname;

	node["turn"].Integer() = turn;
	node["day"].Integer() = day;
	node["week"].Integer() = week;
	node["dayOfWeek"].Integer() = dayOfWeek;

	if (!callback)
		return node;

	const auto mapSize = callback->getMapSize();
	node["mapWidth"].Integer() = mapSize.x;
	node["mapHeight"].Integer() = mapSize.y;
	node["mapLevels"].Integer() = mapSize.z;

	node["resources"] = exportPlayerResources();
	node["towns"] = exportTowns();
	node["heroes"] = exportHeroes();

	const int heroCount = static_cast<int>(callback->getHeroesInfo().size());
	const int maxHeroes = callback->getSettings().getInteger(EGameSettings::HEROES_PER_PLAYER_ON_MAP_CAP);
	node["heroCount"].Integer() = heroCount;
	node["maxHeroes"].Integer() = maxHeroes;
	node["canRecruitHero"].Bool() = heroCount < maxHeroes;

	if (const auto playerId = callback->getPlayerID())
	{
		node["player"].String() = playerId->toString();
		node["exiled"].Bool() = callback->howManyTowns() == 0;
	}

	return node;
}

VCMI_LIB_NAMESPACE_END
