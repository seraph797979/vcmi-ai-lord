/**
 * Lord agent service entry point.
 *
 * Hosts an MCP server over localhost HTTP. The VCMI engine acts as the MCP client
 * and calls three tools:
 *   - plan_turn          : receive a fog-filtered snapshot, return a task batch
 *   - replan_after_stop  : same, after a breakpoint fired mid-turn
 *   - report_result      : tell the service how the turn/match went (feeds memory)
 *   - status             : health and budget introspection, used during testing
 *
 * Every LLM call is logged in full (prompt + untouched raw response), because the
 * project requirement is to be able to explain any bad decision after the fact.
 */
import { McpServer } from '@modelcontextprotocol/sdk/server/mcp.js';
import { StreamableHTTPServerTransport } from '@modelcontextprotocol/sdk/server/streamableHttp.js';
import { createServer } from 'node:http';
import { z } from 'zod';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';
import { existsSync, mkdirSync } from 'node:fs';

import { LlmClient, getConfig, tierConfig } from './llm.mjs';
import { createLordGraph } from './lord-graph.mjs';
import { LlmCallLogger } from './llm-log.mjs';
import { getLogConfig, createConsoleLogger } from './log-config.mjs';
import { LordMemory } from './memory.mjs';
import { LordSession, SessionManager } from './session.mjs';
import { CouncilCoordinator } from './council.mjs';
import { queryRule, retrieveStrategySuggestions } from './knowledge.mjs';
import { buildTrajectoryMessage, parseReflection, REFLECTION_PROMPT, adjustWeights } from './reflect.mjs';

const here = dirname(fileURLToPath(import.meta.url));
const projectRoot = join(here, '..', '..');

// Load agent/.env when present so the service can be started without exporting
// variables in every shell. Real environment variables still win.
const envFile = join(here, '..', '.env');
let envLoaded = false;
let envError = null;
if (existsSync(envFile)) {
  try {
    process.loadEnvFile(envFile);
    envLoaded = true;
  } catch (e) {
    envError = e.message;
  }
}

const logConfig = getLogConfig();
const log = createConsoleLogger({ enabled: logConfig.console, scope: 'vcmilord' });
if (envLoaded)
  log.info(`loaded ${envFile}`);
else if (envError)
  log.warn(`.env ignored: ${envError}`);

const PORT = Number(process.env.VCMILORD_PORT || 8787);
const HOST = process.env.VCMILORD_HOST || '127.0.0.1';
const LOG_ROOT = process.env.VCMILORD_LOG_DIR || join(projectRoot, 'userdata', 'llm-logs');
const MEMORY_PATH = process.env.VCMILORD_MEMORY_DB || join(projectRoot, 'userdata', 'llm-memory.sqlite');
const MEMORY_ENABLED = String(process.env.VCMILORD_MEMORY ?? '1') !== '0';

let llmConfig;
try {
  llmConfig = getConfig();
} catch (e) {
  log.error(`LLM configuration failed: ${e.message}`);
  process.exit(1);
}
const llm = new LlmClient(llmConfig);
if (!llm.isConfigured()) {
  log.error(`LLM_API_KEY is not set for provider '${llmConfig.providerId}' (expected env ${llmConfig.apiKeyEnv}); refusing to start`);
  process.exit(1);
}
const graph = createLordGraph(llm);

/** Shared memory; every player reads/writes the same experience pool but via tags. */
const memory = new LordMemory({ filepath: MEMORY_PATH });
if (MEMORY_ENABLED) {
  const opened = memory.open();
  if (opened.ok) {
    log.info(`memory sqlite ready at ${MEMORY_PATH} (migrations ${opened.applied}/${opened.total})`);
  } else {
    log.warn(`memory disabled: ${opened.error}`);
  }
} else {
  log.info('memory disabled by configuration');
}

/** Strategy weights survive across games, kept next to the memory db. */
const strategyWeights = {};

let sessions;
const councilCoordinator = new CouncilCoordinator({
  // The coordinator may ask another ally's session to speak in the shared
  // alliance council. SessionManager creates that session on demand.
  getSession: (player) => sessions.get(player),
});
sessions = new SessionManager((player) => {
  const logger = new LlmCallLogger({
    logRoot: LOG_ROOT,
    gameId: 'vcmilord',
    player,
    consoleEnabled: logConfig.console,
    fileEnabled: logConfig.file,
    reasoningEffort: llmConfig.reasoningEffort,
    thinkingMode: llmConfig.thinkingMode,
  });
  return new LordSession({
    player,
    graph,
    llm,
    logger,
    memory: MEMORY_ENABLED ? memory : null,
    councilCoordinator,
  });
});

/** Rebuilds the MCP server for each request (stateless HTTP transport). */
function buildServer() {
  const server = new McpServer({ name: 'vcmilord-mcp', version: '0.1.0' });

  server.registerTool(
    'plan_turn',
    {
      title: 'Plan turn',
      description:
        'Given a fog-filtered state snapshot for one player, return the strategic intent and a batch of structured tasks.',
      inputSchema: {
        payload: z.string().describe('JSON string: { player, turn, reasoningTier, maxCallsPerTurn, contextLimit, state }'),
      },
    },
    async ({ payload }) => {
      let request;
      try {
        request = JSON.parse(payload);
      } catch (e) {
        return {
          content: [{ type: 'text', text: JSON.stringify({ intent: '', tasks: [], error: `bad payload: ${e.message}` }) }],
        };
      }

      const player = String(request.player ?? 'unknown');
      const session = sessions.get(player);

      session.maxCallsPerTurn = request.maxCallsPerTurn ?? session.maxCallsPerTurn;
      session.contextLimit = request.contextLimit ?? session.contextLimit;

      const tier = request.reasoningTier ?? request.tier ?? 1;
      session.beginTurn({ turn: request.turn ?? 0, day: request.state?.day, state: request.state ?? {}, tier, planningAttempt: request.planningAttempt ?? null });

      // Live console trace: the operator watches this window, so show what the
      // engine sent and what the lord decided, without needing to open log files.
      const st = request.state ?? {};
      const heroes = Array.isArray(st.heroes) ? st.heroes.length : 0;
      const towns = Array.isArray(st.towns) ? st.towns.length : 0;
      log.info('tool plan_turn request', {
        player,
        turn: request.turn,
        dayOfWeek: st.dayOfWeek,
        tier,
        maxCallsPerTurn: request.maxCallsPerTurn,
        planningAttempt: request.planningAttempt,
        council: request.council ?? null,
        councilReconvene: request.councilReconvene === true,
        heroes,
        towns,
        visibleObjects: (st.visibleObjects ?? []).length,
        resources: st.resources ?? {},
      });

      const result = await session.planTurn({
        reason: 'plan_turn',
        tier,
        council: request.council ?? null,
        councilReconvene: request.councilReconvene === true,
      });

      if (result.error) {
        log.error(`tool plan_turn rejected: ${result.error}`, {
          errorCode: result.errorCode,
          validationRejected: result.validationRejected,
        });
      } else {
        log.info(`tool plan_turn result intent=${result.intent} tasks=${result.tasks.length}`, result.tasks);
      }

      return { content: [{ type: 'text', text: JSON.stringify(result) }] };
    }
  );

  server.registerTool(
    'replan_after_stop',
    {
      title: 'Replan after breakpoint',
      description:
        'Called when the executor hit a stop condition mid-turn. Returns a revised task batch for the same player.',
      inputSchema: {
        payload: z
          .string()
          .describe('JSON string: { player, turn, reasoningTier, stoppedTaskId, stopReason, state }'),
      },
    },
    async ({ payload }) => {
      let request;
      try {
        request = JSON.parse(payload);
      } catch (e) {
        return {
          content: [{ type: 'text', text: JSON.stringify({ intent: '', tasks: [], error: `bad payload: ${e.message}` }) }],
        };
      }

      const player = String(request.player ?? 'unknown');
      const session = sessions.get(player);
      const tier = request.reasoningTier ?? 1;

      session.maxCallsPerTurn = request.maxCallsPerTurn ?? session.maxCallsPerTurn;
      session.contextLimit = request.contextLimit ?? session.contextLimit;
      session.beginTurn({ turn: request.turn ?? 0, day: request.state?.day, state: request.state ?? {}, tier });

      log.info('tool replan_after_stop request', {
        player,
        turn: request.turn,
        tier,
        stoppedTask: request.stoppedTaskId ?? null,
        stopReason: request.stopReason ?? null,
        importantReport: request.importantReport,
        council: request.council ?? null,
        councilReconvene: request.councilReconvene === true,
      });

      const result = await session.planTurn({
        reason: 'replan_after_stop',
        stopReason: String(request.stopReason ?? 'unknown'),
        stoppedTaskId: String(request.stoppedTaskId ?? ''),
        tier,
        importantReport: request.importantReport !== false,
        council: request.council ?? null,
        councilReconvene: request.councilReconvene === true,
      });

      if (result.error) {
        log.error(`tool replan_after_stop rejected: ${result.error}`, {
          errorCode: result.errorCode,
          validationRejected: result.validationRejected,
        });
      } else {
        log.info(`tool replan_after_stop result intent=${result.intent} tasks=${result.tasks.length}`, result.tasks);
      }

      return { content: [{ type: 'text', text: JSON.stringify(result) }] };
    }
  );

  server.registerTool(
    'report_result',
    {
      title: 'Report result',
      description:
        'Report the match outcome and per-turn trajectory so the service can run the reflection pass and update long-term memory.',
      inputSchema: {
        payload: z.string().describe('JSON string: { player, outcome, finalState? }'),
      },
    },
    async ({ payload }) => {
      let request;
      try {
        request = JSON.parse(payload);
      } catch (e) {
        return { content: [{ type: 'text', text: JSON.stringify({ ok: false, error: `bad payload: ${e.message}` }) }] };
      }

      const player = String(request.player ?? 'unknown');
      if (!sessions.has(player)) {
        return { content: [{ type: 'text', text: JSON.stringify({ ok: false, error: 'unknown session' }) }] };
      }

      const session = sessions.get(player);
      const trajectory = session.getTrajectory();

      if (!llm.isConfigured()) {
        return { content: [{ type: 'text', text: JSON.stringify({ ok: false, error: 'LLM not configured' }) }] };
      }

      const messages = [
        { role: 'system', content: REFLECTION_PROMPT },
        {
          role: 'user',
          content: buildTrajectoryMessage({
            player,
            outcome: request.outcome ?? 'unknown',
            turns: trajectory,
            finalState: request.finalState ?? null,
          }),
        },
      ];

      const reflectionEffort = llmConfig.reasoningEffort;
      const reply = await llm.complete(messages, { jsonMode: true });
      const parsed = parseReflection(reply.text);

      // Persist the reflection exchange too: it is also an LLM call and can be wrong.
      await session.logger.logCall({
        turn: session.turn,
        day: null,
        reason: 'report_result',
        level: 'reflection',
        reasoningEffort: reflectionEffort,
        thinkingMode: llmConfig.thinkingMode,
        finishReason: reply.finishReason ?? null,
        retryCount: reply.retryCount ?? 0,
        retryAttempts: reply.retryAttempts ?? [],
        durationMs: reply.durationMs,
        usage: reply.usage,
        success: parsed.ok,
        error: reply.error ?? parsed.error,
        validation: parsed.ok ? { ok: true } : { ok: false, code: 'REFLECTION_PARSE', message: parsed.error },
        request: JSON.stringify(messages),
        rawResponse: reply.raw ?? reply.text,
        parsed: parsed.ok ? parsed : null,
      });

      if (!parsed.ok) {
        return { content: [{ type: 'text', text: JSON.stringify({ ok: false, error: parsed.error }) }] };
      }

      // Update strategy weights and store the distilled lessons.
      Object.assign(strategyWeights, adjustWeights(strategyWeights, parsed.scores));

      let stored = 0;
      for (const lesson of parsed.lessons) {
        const res = await memory.remember({
          tags: lesson.tags,
          summary: lesson.summary,
          outcome: lesson.outcome,
          weight: lesson.weight,
        });
        if (res.ok) stored += 1;
      }

      return {
        content: [
          {
            type: 'text',
            text: JSON.stringify({
              ok: true,
              lessons: parsed.lessons.length,
              stored,
              scores: parsed.scores,
              weights: strategyWeights,
            }),
          },
        ],
      };
    }
  );

  server.registerTool(
    'retrieve_strategy_suggestions',
    {
      title: 'Retrieve strategy suggestions',
      description: 'Return strategy-pack suggestions relevant to a scene tag or to the supplied state.',
      inputSchema: {
        contextTag: z.string().optional(),
        payload: z.string().optional().describe('JSON string of a state snapshot, optional'),
      },
    },
    async ({ contextTag, payload }) => {
      let state = null;
      if (payload) {
        try {
          state = JSON.parse(payload);
        } catch {
          state = null;
        }
      }
      const suggestions = retrieveStrategySuggestions(contextTag ?? null, state, 5);
      return { content: [{ type: 'text', text: JSON.stringify({ suggestions }) }] };
    }
  );

  server.registerTool(
    'query_rule',
    {
      title: 'Query rule',
      description: 'Look up one rarely needed game rule by topic.',
      inputSchema: { topic: z.string() },
    },
    async ({ topic }) => {
      const rule = queryRule(topic);
      return { content: [{ type: 'text', text: JSON.stringify(rule) }] };
    }
  );

  server.registerTool(
    'status',
    {
      title: 'Status',
      description: 'Health and budget introspection for the running sessions.',
      inputSchema: { player: z.string().optional() },
    },
    async ({ player }) => {
      const target = player ? sessions.get(player) : null;
      return {
        content: [
          {
            type: 'text',
            text: JSON.stringify({
              ok: true,
              llmConfigured: llm.isConfigured(),
              provider: {
                id: llmConfig.providerId,
                name: llmConfig.providerName,
                baseUrl: llmConfig.endpoint,
                model: llmConfig.model,
                apiKeyEnv: llmConfig.apiKeyEnv,
                reasoningEffort: llmConfig.reasoningEffort,
                thinkingMode: llmConfig.thinkingMode,
                source: llmConfig.source,
              },
              model: llmConfig.model,
              reasoningEffort: llmConfig.reasoningEffort,
              memoryEnabled: memory.enabled,
              logRoot: LOG_ROOT,
              logConsole: logConfig.console,
              logFile: logConfig.file,
              sessions: sessions.players(),
              player: target
                ? {
                    turn: target.turn,
                    callsThisTurn: target.callsThisTurn,
                    budgetLeft: target.budgetLeft,
                    lastIntent: target.lastIntent,
                    tier: tierConfig(target.tier ?? 1),
                  }
                : null,
              strategyWeights,
            }),
          },
        ],
      };
    }
  );

  return server;
}

if (logConfig.file)
  mkdirSync(LOG_ROOT, { recursive: true });

const httpServer = createServer(async (req, res) => {
  if (!req.url?.startsWith('/mcp')) {
    res.writeHead(404, { 'content-type': 'application/json' });
    res.end(JSON.stringify({ error: 'not found' }));
    return;
  }

  try {
    const transport = new StreamableHTTPServerTransport({ sessionIdGenerator: undefined });
    const server = buildServer();
    res.on('close', () => {
      transport.close();
      server.close();
    });
    await server.connect(transport);
    await transport.handleRequest(req, res);
  } catch (e) {
    log.error(`MCP request failed: ${e.message}`);
    if (!res.headersSent) {
      res.writeHead(500, { 'content-type': 'application/json' });
      res.end(JSON.stringify({ error: e.message }));
    }
  }
});

httpServer.listen(PORT, HOST, () => {
  log.info(`MCP server listening on http://${HOST}:${PORT}/mcp`);
  log.info(
    `LLM provider=${llmConfig.providerId} (${llmConfig.providerName}) ` +
      `endpoint=${llmConfig.endpoint} model=${llmConfig.model} ` +
      `authHeader=${llmConfig.authHeader} reasoningEffort=${llmConfig.reasoningEffort || '(default)'} ` +
      `thinkingMode=${llmConfig.thinkingMode || '(default)'} configured=${llm.isConfigured()}`
  );
  log.info(
    `logs console=${logConfig.console} file=${logConfig.file} fileDir=${LOG_ROOT}`
  );
});

for (const signal of ['SIGINT', 'SIGTERM']) {
  process.on(signal, () => {
    log.info(`${signal} received, shutting down`);
    httpServer.close(() => {
      memory.close();
      process.exit(0);
    });
  });
}
