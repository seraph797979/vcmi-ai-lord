/*
 * LlmLordGuard.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

#include "LlmTaskSchema.h"
#include "../../../lib/constants/EntityIdentifiers.h"

VCMI_LIB_NAMESPACE_BEGIN

class CCallback;
class CGHeroInstance;
class CGTownInstance;

/// Hard-coded state constraints that outrank any intent coming from the LLM
/// (requirements §4.4). Every rejected intent is answered with a short,
/// machine readable hint so the lord agent can replan inside legal options
/// instead of guessing why nothing happened.
class LlmLordGuard
{
public:
	LlmLordGuard(const CCallback * callback, PlayerColor player);

	/// Validates one task against the current game state.
	LlmTaskValidation validateTask(const LlmTask & task) const;

	/// True when the player owns no town at all (exile state).
	bool isExiled() const;

	/// Remaining movement points of the hero, or -1 when the hero is unknown.
	int heroMovementPoints(int heroId) const;

	/// Looks up a hero owned by this player, null when absent or foreign.
	const CGHeroInstance * findOwnedHero(int heroId) const;

	/// Looks up a town owned by this player, null when absent or foreign.
	const CGTownInstance * findOwnedTown(int heroId) const;

private:
	LlmTaskValidation reject(const std::string & code, const std::string & message, int taskIndex = -1) const;

	const CCallback * callback;
	PlayerColor player;
};

VCMI_LIB_NAMESPACE_END
