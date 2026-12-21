/*
 * LlmMcpClient.h, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */

#pragma once

#include <boost/asio.hpp>

VCMI_LIB_NAMESPACE_BEGIN

class JsonNode;

/// Minimal MCP (Model Context Protocol) client used by the LLM lord AI.
///
/// Scope is deliberately small: only the JSON-RPC methods the engine actually
/// needs are implemented — `initialize`, `tools/list` and `tools/call`. Anything
/// larger (resources, prompts, sampling) belongs to the agent service; keeping
/// the C++ surface thin limits the maintenance cost of this GPL codebase.
///
/// Transport is HTTP over localhost, matching the agreed architecture. Every
/// request is synchronous: the bot blocks on its own thread waiting for the
/// agent's reply, which is acceptable because the agent is a local process.
///
/// NOTE: this class never reads game state; callers must hand it an already
/// fog-filtered snapshot. See LlmStateExporter for that.
class LlmMcpClient
{
public:
	LlmMcpClient();
	~LlmMcpClient();

	LlmMcpClient(const LlmMcpClient &) = delete;
	LlmMcpClient & operator=(const LlmMcpClient &) = delete;

	/// "host:port" of the local agent service, e.g. "127.0.0.1:8787".
	void setEndpoint(const std::string & hostPort);
	std::string getEndpoint() const;

	/// Request path on the agent service (default "/mcp").
	void setPath(const std::string & requestPath);

	/// Per-request socket timeout in milliseconds.
	void setTimeout(int timeoutMs);
	int getTimeout() const;

	/// Performs the MCP handshake. Returns false on failure (the agent service
	/// may simply not be running), leaving the client in disconnected state.
	bool connect(std::string & error);

	bool isConnected() const;

	/// Sends one JSON-RPC request and returns the raw JSON response body.
	/// Returns false and fills `error` on transport or JSON-RPC level failure.
	bool callRaw(const std::string & method, const JsonNode & params, JsonNode & result, std::string & error);

	/// Convenience wrapper for `tools/call`.
	bool callTool(const std::string & toolName, const JsonNode & arguments, JsonNode & result, std::string & error);

	/// Lists the tool names advertised by the agent.
	bool listTools(std::vector<std::string> & toolNames, std::string & error);

private:
	/// Sends one HTTP POST carrying a JSON-RPC request; returns the body and
	/// captures transport-level failures into `error`.
	bool postJson(const std::string & requestBody, std::string & responseBody, std::string & error);

	std::string endpoint;
	std::string path;
	int timeoutMs;
	bool connected;
	int nextRequestId;
};

VCMI_LIB_NAMESPACE_END
