/*
 * LlmStateExporter.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

VCMI_LIB_NAMESPACE_BEGIN

class CCallback;
class JsonNode;

/// Builds the per-turn state snapshot handed to the lord agent.
///
/// HARD CONSTRAINT: this is the only place allowed to assemble data for the LLM,
/// and every map entity it emits must come from fog-filtered accessors
/// (`getTile`, `getVisitableObjs`, `getTownsInfo`, `getHeroesInfo`). Never read
/// `CGameState` map objects directly here — doing so would hand the agent
/// information behind the fog of war and silently invalidate the whole project.
///
/// See requirements §4.3 (what the lord sees) and §9 (isolation).
class LlmStateExporter
{
public:
	explicit LlmStateExporter(const CCallback * callback);

	/// Full snapshot: player resources, towns, heroes, visible enemies and
	/// visible objects, map size and turn timing.
	JsonNode exportSnapshot(int turn, int day, int week, int dayOfWeek) const;

	/// Compact snapshot used when the context budget is tight: drops object
	/// lists and keeps only the aggregates needed for a coarse decision.
	JsonNode exportCompactSnapshot(int turn, int day, int week, int dayOfWeek) const;

private:
	JsonNode exportPlayerResources() const;
	JsonNode exportTowns() const;
	JsonNode exportHeroes() const;
	JsonNode exportVisibleObjects() const;
	JsonNode exportAllies() const;

	const CCallback * callback;
};

VCMI_LIB_NAMESPACE_END
