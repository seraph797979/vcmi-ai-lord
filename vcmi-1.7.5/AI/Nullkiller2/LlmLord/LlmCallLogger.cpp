/*
 * LlmCallLogger.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "LlmCallLogger.h"

#include "../../../lib/json/JsonNode.h"
#include "../../../lib/logging/CLogger.h"

#include <boost/filesystem.hpp>
#include <chrono>
#include <fstream>

VCMI_LIB_NAMESPACE_BEGIN

namespace
{
	namespace bfs = boost::filesystem;

	std::string padTurn(int turn)
	{
		std::string digits = std::to_string(turn < 0 ? 0 : turn);
		while (digits.size() < 3)
			digits.insert(digits.begin(), '0');
		return digits;
	}

	/// Keeps the on-disk path safe by replacing separators and reserved names.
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
		if (result.empty())
			result = "unknown";
		return result;
	}
}

LlmCallLogger::LlmCallLogger(std::string gameId, std::string player, std::string baseDirectory)
	: gameId(std::move(gameId))
	, player(std::move(player))
{
	const bfs::path root(baseDirectory);
	directory = (root / sanitizeSegment(this->gameId) / sanitizeSegment(this->player)).string();
}

void LlmCallLogger::logCall(int turn,
                            int day,
                            const std::string & endpoint,
                            const std::string & requestJson,
                            const std::string & rawResponse,
                            const JsonNode & parsed,
                            const std::string & validationCode,
                            const std::string & validationMessage,
                            int64_t durationMs,
                            bool success)
{
	try
	{
		const bfs::path dir(directory);
		if (!bfs::exists(dir))
			bfs::create_directories(dir);

		const bfs::path file = dir / ("turn-" + padTurn(turn) + ".jsonl");
		currentLogPath = file.string();

		JsonNode record;
		record["timestamp"].String() = std::to_string(
			std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::system_clock::now().time_since_epoch()).count());
		record["turn"].Integer() = turn;
		record["day"].Integer() = day;
		record["player"].String() = player;
		record["gameId"].String() = gameId;
		record["endpoint"].String() = endpoint;
		record["durationMs"].Integer() = durationMs;
		record["success"].Bool() = success;

		// The prompt exactly as sent — this is the primary debugging artifact.
		record["request"].String() = requestJson;
		// Untouched response text; kept even when parsing failed.
		record["rawResponse"].String() = rawResponse;
		record["parsed"] = parsed;

		record["validation"]["code"].String() = validationCode;
		record["validation"]["message"].String() = validationMessage;

		std::ofstream out(file.string(), std::ios::app | std::ios::binary);
		if (!out)
		{
			logGlobal->warn("LLM log: cannot open %s for append", file.string());
			return;
		}
		out << record.toCompactString() << '\n';
	}
	catch (const std::exception & e)
	{
		// Logging must never break a turn, so degrade to the engine log.
		logGlobal->warn("LLM log write failed: %s", e.what());
	}
}

std::string LlmCallLogger::getCurrentLogPath() const
{
	return currentLogPath;
}

VCMI_LIB_NAMESPACE_END
