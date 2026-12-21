/*
 * LlmCallLogger.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

VCMI_LIB_NAMESPACE_BEGIN

class JsonNode;

/// Persists every LLM round-trip so a bad decision can be diagnosed afterwards.
///
/// The user asked explicitly for this before any testing (2026-12-11): when the
/// lord agent misjudges something we need the exact prompt that was sent and the
/// exact text that came back. Storing only the parsed structure is useless for
/// that, because parse failures lose the evidence.
///
/// Layout: <userData>/llm-logs/<gameId>/<player>/turn-NNN.jsonl
/// One JSON object per call: request, raw response, parsed result, validation,
/// timing and metadata.
class LlmCallLogger
{
public:
	/// `gameId` should be stable for one match (e.g. map name + start timestamp),
	/// `player` is the acting bot. Missing directories are created on demand.
	LlmCallLogger(std::string gameId, std::string player, std::string baseDirectory);

	/// Appends one call record. `requestJson` is the full prompt/payload sent,
	/// `rawResponse` is the untouched response text, `parsed` and `validation`
	/// capture what we made of it. Never throws: logging must not break a turn.
	void logCall(int turn,
	             int day,
	             const std::string & endpoint,
	             const std::string & requestJson,
	             const std::string & rawResponse,
	             const JsonNode & parsed,
	             const std::string & validationCode,
	             const std::string & validationMessage,
	             int64_t durationMs,
	             bool success);

	/// Absolute path of the current log file (empty until first write).
	std::string getCurrentLogPath() const;

private:
	std::string currentLogPath;
	std::string directory;
	std::string gameId;
	std::string player;
};

VCMI_LIB_NAMESPACE_END
