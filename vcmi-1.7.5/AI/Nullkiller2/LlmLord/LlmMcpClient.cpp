/*
 * LlmMcpClient.cpp, part of VCMI engine
 *
 * Authors: listed in file AUTHORS in main folder
 *
 * License: GNU General Public License v2.0 or later
 * Full text of license available in license.txt file, in main folder
 *
 */
#include "StdInc.h"
#include "LlmMcpClient.h"

#include "../../../lib/json/JsonNode.h"
#include "../../../lib/logging/CLogger.h"

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/version.hpp>

VCMI_LIB_NAMESPACE_BEGIN

namespace
{
	namespace beast = boost::beast;
	namespace http = beast::http;
	namespace net = boost::asio;
	using tcp = net::ip::tcp;

	/// Splits "host:port" into its parts, defaulting the port to 8787.
	std::pair<std::string, std::string> splitHostPort(const std::string & hostPort)
	{
		const auto pos = hostPort.rfind(':');
		if (pos == std::string::npos)
			return { hostPort.empty() ? "127.0.0.1" : hostPort, "8787" };
		return { hostPort.substr(0, pos), hostPort.substr(pos + 1) };
	}

	/// Extracts the JSON payload from an SSE body.
	///
	/// The MCP Streamable HTTP server wraps replies as `event: message` followed by
	/// one or more `data: <json>` lines. A plain JSON body is returned unchanged so
	/// the client also works against servers that answer without SSE framing.
	std::string extractSseData(const std::string & body)
	{
		const auto trimmedStart = body.find_first_not_of(" \t\r\n");
		if (trimmedStart == std::string::npos)
			return body;

		if (body[trimmedStart] == '{')
			return body;

		std::string collected;
		size_t pos = 0;
		while (pos < body.size())
		{
			const size_t lineEnd = body.find('\n', pos);
			const size_t end = lineEnd == std::string::npos ? body.size() : lineEnd;
			std::string line = body.substr(pos, end - pos);

			// Strip a trailing CR from CRLF framing.
			if (!line.empty() && line.back() == '\r')
				line.pop_back();

			if (line.rfind("data:", 0) == 0)
			{
				std::string value = line.substr(5);
				if (!value.empty() && value.front() == ' ')
					value.erase(value.begin());
				collected += value;
			}

			pos = end == body.size() ? body.size() : end + 1;
		}

		return collected.empty() ? body : collected;
	}
}

LlmMcpClient::LlmMcpClient()
	: endpoint("127.0.0.1:8787")
	, path("/mcp")
	, timeoutMs(30000)
	, connected(false)
	, nextRequestId(1)
{
}

LlmMcpClient::~LlmMcpClient() = default;

void LlmMcpClient::setEndpoint(const std::string & hostPort)
{
	endpoint = hostPort;
	connected = false;
}

std::string LlmMcpClient::getEndpoint() const
{
	return endpoint;
}

void LlmMcpClient::setPath(const std::string & requestPath)
{
	path = requestPath.empty() ? std::string("/mcp") : requestPath;
}

void LlmMcpClient::setTimeout(int newTimeoutMs)
{
	timeoutMs = newTimeoutMs > 0 ? newTimeoutMs : 30000;
}

int LlmMcpClient::getTimeout() const
{
	return timeoutMs;
}

bool LlmMcpClient::isConnected() const
{
	return connected;
}

bool LlmMcpClient::postJson(const std::string & requestBody, std::string & responseBody, std::string & error)
{
	try
	{
		const auto [host, port] = splitHostPort(endpoint);

		net::io_context ioc;
		tcp::resolver resolver(ioc);
		beast::tcp_stream stream(ioc);

		const auto results = resolver.resolve(host, port);
		stream.connect(results);

		// Bound every blocking operation so a wedged agent cannot hang the turn.
		stream.expires_after(std::chrono::milliseconds(timeoutMs));

		http::request<http::string_body> req { http::verb::post, path, 11 };
		req.set(http::field::host, host);
		req.set(http::field::user_agent, "VCMI-LlmLord/0.1");
		req.set(http::field::content_type, "application/json");
		req.set(http::field::accept, "application/json, text/event-stream");
		req.body() = requestBody;
		req.prepare_payload();

		http::write(stream, req);

		beast::flat_buffer buffer;
		http::response<http::string_body> res;
		http::read(stream, buffer, res);

		if (res.result() != http::status::ok)
		{
			error = "agent service returned HTTP " + std::to_string(res.result_int());
			return false;
		}

		responseBody = res.body();

		beast::error_code ec;
		stream.socket().shutdown(tcp::socket::shutdown_both, ec);
		return true;
	}
	catch (const std::exception & e)
	{
		error = std::string("MCP transport error: ") + e.what();
		return false;
	}
}

bool LlmMcpClient::callRaw(const std::string & method, const JsonNode & params, JsonNode & result, std::string & error)
{
	const int id = nextRequestId++;

	JsonNode request;
	request["jsonrpc"].String() = "2.0";
	request["id"].Integer() = id;
	request["method"].String() = method;
	request["params"] = params;

	std::string responseBody;
	if (!postJson(request.toCompactString(), responseBody, error))
		return false;

	if (responseBody.empty())
	{
		error = "empty response body from agent service";
		return false;
	}

	try
	{
		// The agent answers over the MCP Streamable HTTP transport, which frames each
		// reply as a server-sent event:
		//     event: message
		//     data: {"jsonrpc":"2.0","id":1,"result":{...}}
		// Parse the JSON payload out of the `data:` line(s) instead of treating the
		// whole body as JSON, otherwise every reply looks like it has no result.
		std::string payload = extractSseData(responseBody);

		JsonNode response(reinterpret_cast<const std::byte *>(payload.data()), payload.size(), "mcp-response");

		if (!response["error"].isNull())
		{
			const JsonNode & errNode = response["error"];
			error = errNode["message"].isString() ? errNode["message"].String() : "JSON-RPC error";
			if (errNode["code"].isNumber())
				error = "JSON-RPC error " + std::to_string(errNode["code"].Integer()) + ": " + error;
			return false;
		}

		if (response["result"].isNull())
		{
			error = "JSON-RPC response has no result for method '" + method + "'";
			return false;
		}

		result = response["result"];
		return true;
	}
	catch (const std::exception & e)
	{
		error = std::string("failed to parse JSON-RPC response: ") + e.what();
		return false;
	}
}

bool LlmMcpClient::callTool(const std::string & toolName, const JsonNode & arguments, JsonNode & result, std::string & error)
{
	JsonNode params;
	params["name"].String() = toolName;
	params["arguments"] = arguments;

	return callRaw("tools/call", params, result, error);
}

bool LlmMcpClient::listTools(std::vector<std::string> & toolNames, std::string & error)
{
	JsonNode result;
	if (!callRaw("tools/list", JsonNode(), result, error))
		return false;

	toolNames.clear();
	try
	{
		if (!result["tools"].isVector())
		{
			error = "tools/list result has no tools array";
			return false;
		}

		for (const JsonNode & tool : result["tools"].Vector())
		{
			if (tool["name"].isString())
				toolNames.push_back(tool["name"].String());
		}
	}
	catch (const std::exception & e)
	{
		error = std::string("failed to parse tools/list: ") + e.what();
		return false;
	}

	return true;
}

bool LlmMcpClient::connect(std::string & error)
{
	// MCP handshake: initialize with the client capabilities we actually support.
	JsonNode params;
	params["protocolVersion"].String() = "2024-11-05";
	params["capabilities"].Struct() = {};
	params["clientInfo"]["name"].String() = "vcmilord-vcmi-client";
	params["clientInfo"]["version"].String() = "0.1.0";

	JsonNode result;
	if (!callRaw("initialize", params, result, error))
	{
		connected = false;
		return false;
	}

	// Best-effort notification; a failure here does not break the session
	// because not every server requires it.
	std::string ignored;
	JsonNode notification;
	notification["jsonrpc"].String() = "2.0";
	notification["method"].String() = "notifications/initialized";
	postJson(notification.toCompactString(), ignored, ignored);

	connected = true;
	logGlobal->info("LLM MCP client connected to %s", endpoint);
	return true;
}

VCMI_LIB_NAMESPACE_END
