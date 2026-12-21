// Smoke test: start an MCP server over HTTP, connect a client to it,
// list tools and call one. Fully local.
import { McpServer } from '@modelcontextprotocol/sdk/server/mcp.js';
import { StreamableHTTPServerTransport } from '@modelcontextprotocol/sdk/server/streamableHttp.js';
import { Client } from '@modelcontextprotocol/sdk/client/index.js';
import { StreamableHTTPClientTransport } from '@modelcontextprotocol/sdk/client/streamableHttp.js';
import { createServer } from 'node:http';
import { z } from 'zod';

const PORT = 8787;

function buildMcpServer() {
  const server = new McpServer({ name: 'vcmilord-mcp', version: '0.1.0' });

  server.registerTool(
    'ping',
    {
      title: 'Ping',
      description: 'Health check used by the smoke test.',
      inputSchema: { msg: z.string().optional() },
    },
    async ({ msg }) => ({
      content: [{ type: 'text', text: `pong:${msg ?? 'none'}` }],
    })
  );

  server.registerTool(
    'get_state',
    {
      title: 'Get state',
      description: 'Return a fog-filtered state snapshot (stub for the smoke test).',
      inputSchema: { player: z.string() },
    },
    async ({ player }) => ({
      content: [
        {
          type: 'text',
          text: JSON.stringify({ player, turn: 1, visibleTiles: 97, totalTiles: 2592 }),
        },
      ],
    })
  );

  return server;
}

// stateless HTTP transport: one transport per request
const httpServer = createServer(async (req, res) => {
  if (!req.url?.startsWith('/mcp')) {
    res.writeHead(404).end();
    return;
  }
  const transport = new StreamableHTTPServerTransport({ sessionIdGenerator: undefined });
  const server = buildMcpServer();
  res.on('close', () => {
    transport.close();
    server.close();
  });
  await server.connect(transport);
  await transport.handleRequest(req, res);
});

await new Promise((resolve) => httpServer.listen(PORT, '127.0.0.1', resolve));
console.log('mcp http server listening on', PORT);

const client = new Client({ name: 'vcmilord-vcmi-client', version: '0.1.0' });
const transport = new StreamableHTTPClientTransport(new URL(`http://127.0.0.1:${PORT}/mcp`));
await client.connect(transport);
console.log('client connected');

const tools = await client.listTools();
console.log('tools =', tools.tools.map((t) => t.name).join(', '));

const pingResult = await client.callTool({ name: 'ping', arguments: { msg: 'hello' } });
console.log('ping ->', pingResult.content[0].text);

const stateResult = await client.callTool({
  name: 'get_state',
  arguments: { player: 'red' },
});
console.log('get_state ->', stateResult.content[0].text);

await client.close();
httpServer.close();
console.log('SMOKE_OK');
