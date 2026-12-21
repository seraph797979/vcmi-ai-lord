/**
 * Durable log of every LLM round-trip, plus optional service-window logging.
 *
 * File log layout:
 *   <logRoot>/<gameId>/<player>/turn-NNN.jsonl
 *
 * File records contain the complete interaction for later analysis:
 * timestamp, player, turn/day, reason, actor, model, reasoning effort, full
 * request messages, raw response, parsed JSON, usage, duration and validation.
 * File writing is controlled by VCMILORD_LOG_FILE.
 *
 * Service-window output is controlled independently by VCMILORD_LOG_CONSOLE and
 * contains the same full interaction plus event() lines for bot/meeting actions.
 */
import { appendFile, mkdir } from 'node:fs/promises';
import { join } from 'node:path';
import { promptHash } from './llm.mjs';
import { getLogConfig } from './log-config.mjs';

function padTurn(turn) {
  const n = Number.isFinite(turn) ? Math.max(0, Math.trunc(turn)) : 0;
  return String(n).padStart(3, '0');
}

function sanitize(segment) {
  return String(segment ?? 'unknown').replace(/[\\/:*?"<>|\u0000-\u001f]/g, '_');
}

export class LlmCallLogger {
  constructor({ logRoot, gameId, player, consoleEnabled, fileEnabled, reasoningEffort = null, thinkingMode = null }) {
    const config = getLogConfig();
    this.logRoot = logRoot;
    this.gameId = sanitize(gameId);
    this.player = sanitize(player);
    this.directory = join(logRoot, this.gameId, this.player);
    this.consoleEnabled = consoleEnabled ?? config.console;
    this.fileEnabled = fileEnabled ?? config.file;
    this.reasoningEffort = reasoningEffort;
    this.thinkingMode = thinkingMode;
    this.lastPath = null;
  }

  get directoryPath() {
    return this.directory;
  }

  /** Console-only event for bot/meeting/orchestration actions. */
  event(level, message, data) {
    if (!this.consoleEnabled)
      return;
    let suffix = '';
    if (data !== undefined) {
      try {
        suffix = `\n${typeof data === 'string' ? data : JSON.stringify(data)}`;
      } catch {
        suffix = `\n${String(data)}`;
      }
    }
    console.error(`[${new Date().toISOString()}] [event] [${this.player}] ${level} ${message}${suffix}`);
  }

  /**
   * Appends one record. Never throws: logging must not break a turn.
   * `rawResponse` is the untouched model output, kept even when parsing failed.
   */
  async logCall(record) {
    const turn = record.turn ?? 0;
    const path = join(this.directory, `turn-${padTurn(turn)}.jsonl`);

    const entry = {
      timestamp: new Date().toISOString(),
      gameId: this.gameId,
      player: this.player,
      turn,
      day: record.day ?? null,
      reason: record.reason ?? 'plan_turn',
      actor: record.actor ?? null,
      level: record.level ?? null,
      model: record.model ?? null,
      reasoningEffort: record.reasoningEffort ?? this.reasoningEffort ?? null,
      thinkingMode: record.thinkingMode ?? this.thinkingMode ?? null,
      durationMs: record.durationMs ?? null,
      usage: record.usage ?? null,
      finishReason: record.finishReason ?? null,
      retryCount: record.retryCount ?? 0,
      retryAttempts: record.retryAttempts ?? [],
      success: record.success ?? false,
      error: record.error ?? null,
      validation: record.validation ?? null,
      promptHash: promptHash(record.request ?? ''),
      request: record.request ?? null,
      rawResponse: record.rawResponse ?? null,
      parsed: record.parsed ?? null,
    };

    if (this.consoleEnabled) {
      console.error(
        `[${entry.timestamp}] [llm] player=${this.player} turn=${entry.turn} day=${entry.day} ` +
          `reason=${entry.reason} actor=${entry.actor ?? '-'} level=${entry.level ?? '-'} ` +
          `model=${entry.model ?? '-'} effort=${entry.reasoningEffort ?? '-'} thinking=${entry.thinkingMode ?? '-'} ` +
          `retry=${entry.retryCount ?? 0} finish=${entry.finishReason ?? '-'} success=${entry.success} ` +
          `durationMs=${entry.durationMs ?? '-'} error=${entry.error ?? '-'}`
      );
      console.error(`[llm] usage: ${JSON.stringify(entry.usage)}`);
      if (Array.isArray(entry.retryAttempts) && entry.retryAttempts.length)
        console.error(`[llm] retryAttempts: ${JSON.stringify(entry.retryAttempts)}`);
      console.error(`[llm] prompt: ${entry.request ?? ''}`);
      console.error(`[llm] response: ${entry.rawResponse ?? ''}`);
      if (entry.parsed !== null)
        console.error(`[llm] parsed: ${JSON.stringify(entry.parsed)}`);
      if (entry.validation !== null)
        console.error(`[llm] validation: ${JSON.stringify(entry.validation)}`);
    }

    if (!this.fileEnabled)
      return null;

    try {
      await mkdir(this.directory, { recursive: true });
      await appendFile(path, `${JSON.stringify(entry)}\n`, 'utf8');
      this.lastPath = path;
    } catch (e) {
      // Degrade to stderr; the game must keep running.
      if (this.consoleEnabled)
        console.error('[llm-log] write failed:', e.message);
    }

    return this.lastPath;
  }
}
