/*
 * LlmIntentBroadcaster.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

#include "../../../lib/constants/EntityIdentifiers.h"

VCMI_LIB_NAMESPACE_BEGIN

class CCallback;

/// Surfaces the lord's current intent to the human player.
///
/// The user asked for a way to watch the opponent's strategy in real time, the
/// same way the battle log lets you follow a fight (2026-12-11). Two channels are
/// used because they serve different purposes:
///   - the engine log, which is what a developer reads while tuning;
///   - a small JSON status file next to the logs, which a separate viewer window
///     can poll without touching the running game.
///
/// We deliberately do not open a modal dialog: it would interrupt the human's own
/// turn every time the AI re-planned.
class LlmIntentBroadcaster
{
public:
	LlmIntentBroadcaster(const CCallback * callback, PlayerColor player, const std::string & statusDirectory);

	/// Publishes the latest intent. Safe to call every turn; failures are logged
	/// and swallowed so the game never stops because a status file could not be written.
	void publish(const std::string & intent, const std::string & stateSummary, bool lordActive, int turn);

	/// Path of the file a viewer window can poll.
	std::string getStatusPath() const;

private:
	const CCallback * callback;
	PlayerColor player;
	std::string statusPath;
};

VCMI_LIB_NAMESPACE_END
