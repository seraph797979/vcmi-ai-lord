/*
 * LlmIntentBroadcaster.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "LlmIntentBroadcaster.h"

#include "../../../lib/callback/CCallback.h"
#include "../../../lib/constants/EntityIdentifiers.h"
#include "../../../lib/json/JsonNode.h"
#include "../../../lib/logging/CLogger.h"

#include <boost/filesystem.hpp>
#include <fstream>

VCMI_LIB_NAMESPACE_BEGIN

namespace
{
	namespace bfs = boost::filesystem;

	std::string sanitizeSegment(const std::string & value)
	{
		std::string result;
		result.reserve(value.size());
		for (const char c : value)
		{
			const bool bad = c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
				c == '"' || c == '<' || c == '>' || c == '|' || static_cast<unsigned char>(c) < 0x20;
			result.push_back(bad ? '_' : c);
		}
		return result.empty() ? "unknown" : result;
	}
}

LlmIntentBroadcaster::LlmIntentBroadcaster(const CCallback * callback, PlayerColor player, const std::string & statusDirectory)
	: callback(callback)
	, player(player)
{
	const bfs::path dir(statusDirectory);
	statusPath = (dir / ("intent-" + sanitizeSegment(player.toString()) + ".json")).string();
}

std::string LlmIntentBroadcaster::getStatusPath() const
{
	return statusPath;
}

void LlmIntentBroadcaster::publish(const std::string & intent, const std::string & stateSummary, bool lordActive, int turn)
{
	// Engine log line: this is what a developer greps while tuning prompts.
	logGlobal->info("LLM_INTENT player=%s turn=%d active=%d intent=%s | %s",
		player.toString(), turn, lordActive ? 1 : 0, intent, stateSummary);

	try
	{
		const bfs::path file(statusPath);
		if (!bfs::exists(file.parent_path()))
			bfs::create_directories(file.parent_path());

		JsonNode node;
		node["player"].String() = player.toString();
		node["turn"].Integer() = turn;
		node["lordActive"].Bool() = lordActive;
		node["intent"].String() = intent;
		node["state"].String() = stateSummary;

		// Write via a temporary file and rename so a viewer never reads a half file.
		const bfs::path tmp = file.string() + ".tmp";
		{
			std::ofstream out(tmp.string(), std::ios::binary | std::ios::trunc);
			if (!out)
			{
				logGlobal->warn("LLM intent: cannot open %s", tmp.string());
				return;
			}
			out << node.toString() << '\n';
		}
		bfs::rename(tmp, file);
	}
	catch (const std::exception & e)
	{
		logGlobal->warn("LLM intent publish failed: %s", e.what());
	}
}

VCMI_LIB_NAMESPACE_END
