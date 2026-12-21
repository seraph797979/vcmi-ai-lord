/**
 * LLM access layer for the lord agent.
 *
 * Design notes:
 * - The model is addressed through an OpenAI-compatible Chat Completions API, so
 *   the same code works against DeepSeek, OpenAI, a local llama.cpp server or an
 *   Ollama endpoint by changing configuration only.
 * - Text-only. No vision, per requirements §10.
 * - Every call returns the raw text untouched alongside the parsed result: the
 *   caller persists both (requirements: full LLM logs are mandatory before any
 *   testing).
 */
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const DEFAULT_ENDPOINT = 'https://api.deepseek.com/v1';
const DEFAULT_MODEL = 'deepseek-chat';
export const MODELS_FILE_PATH = join(dirname(fileURLToPath(import.meta.url)), '..', 'models.json');

/**
 * Reasoning tiers control how many reflection passes the graph may run and how
 * much of the state is included. They are independent from the AI difficulty.
 *
 * `strong` is defined for completeness but is NOT selectable in this build: it is
 * the strongest single-agent mode and the most token-hungry one, so the lobby
 * control is greyed out and both the C++ side and tierConfig() clamp it away.
 */
export const REASONING_TIERS = {
  // UI labels none/low/medium/high. NONE disables DeepSeek thinking entirely;
  // low/medium/high map to reasoning_effort low/high/max.
  none: { maxReflections: 0, includeVisibleObjects: true, maxObjectEntries: 40, thinkingMode: 'disabled', reasoningEffort: null },
  weak: { maxReflections: 0, includeVisibleObjects: true, maxObjectEntries: 40, thinkingMode: 'enabled', reasoningEffort: 'low' },
  medium: { maxReflections: 1, includeVisibleObjects: true, maxObjectEntries: 40, thinkingMode: 'enabled', reasoningEffort: 'high' },
  strong: { maxReflections: 2, includeVisibleObjects: true, maxObjectEntries: 120, thinkingMode: 'enabled', reasoningEffort: 'max' },
};

/** Tiers a shipped build is allowed to run when the request did not opt into dev builds. */
const ALLOWED_TIERS = new Set(['none', 'weak', 'medium']);

/**
 * Loads models.json and resolves the selected provider. The key is never stored
 * in models.json: it is read from the environment variable named by apiKeyEnv.
 */
export function loadModelsConfig(env = process.env, filePath = MODELS_FILE_PATH) {
  const raw = JSON.parse(readFileSync(filePath, 'utf8'));
  const providers = Array.isArray(raw.providers) ? raw.providers : [];
  if (typeof raw.active !== 'string' || !raw.active.trim())
    throw new Error(`models.json (${filePath}): missing active provider id`);

  const seen = new Set();
  for (const provider of providers) {
    if (!provider || typeof provider !== 'object')
      throw new Error(`models.json (${filePath}): provider entries must be objects`);
    if (typeof provider.id !== 'string' || !provider.id.trim())
      throw new Error(`models.json (${filePath}): provider missing id`);
    if (seen.has(provider.id))
      throw new Error(`models.json (${filePath}): duplicate provider id '${provider.id}'`);
    seen.add(provider.id);
    for (const field of ['baseUrl', 'apiKeyEnv', 'model']) {
      if (typeof provider[field] !== 'string' || !provider[field].trim())
        throw new Error(`models.json (${filePath}): provider '${provider.id}' missing ${field}`);
    }
  }

  const provider = providers.find((p) => p.id === raw.active);
  if (!provider)
    throw new Error(`models.json (${filePath}): active provider '${raw.active}' not found`);

  const apiKey = env[provider.apiKeyEnv] || '';
  return {
    providerId: provider.id,
    providerName: provider.name || provider.id,
    source: 'models.json',
    endpoint: provider.baseUrl,
    apiKey,
    apiKeyEnv: provider.apiKeyEnv,
    model: provider.model,
    authHeader: String(provider.authHeader || 'authorization').toLowerCase(),
    temperature: provider.temperature !== undefined ? Number(provider.temperature) : 0.3,
    maxTokens: provider.maxTokens !== undefined ? Number(provider.maxTokens) : 8192,
    reasoningEffort: provider.reasoningEffort ?? null,
    thinkingMode: String(provider.thinkingMode ?? '').trim().toLowerCase(),
  };
}

export function getConfig(env = process.env, options = {}) {
  // Runtime (real process.env) is driven exclusively by models.json. Explicit
  // env objects are kept for unit tests and legacy tooling.
  if (!options.legacyEnv && (env === process.env || options.filePath))
    return loadModelsConfig(env, options.filePath || MODELS_FILE_PATH);

  // Endpoint resolution order matters: an explicitly configured endpoint wins,
  // and the default only applies when nothing was supplied at all.
  const explicitEndpoint = env.LLM_ENDPOINT || env.VCMILORD_LLM_ENDPOINT || '';
  return {
    endpoint: explicitEndpoint || DEFAULT_ENDPOINT,
    apiKey: env.LLM_API_KEY || env.VCMILORD_LLM_API_KEY || '',
    model: env.LLM_MODEL || env.VCMILORD_LLM_MODEL || DEFAULT_MODEL,
    providerId: 'legacy-env',
    providerName: 'legacy-env',
    source: 'env',
    apiKeyEnv: 'LLM_API_KEY',
    // Default OpenAI-style Authorization: Bearer <key>. The DeepSeek account
    // token is accepted under a custom header instead (x-dsh-auth-token).
    authHeader: (env.LLM_AUTH_HEADER || env.VCMILORD_LLM_AUTH_HEADER || 'authorization').toLowerCase(),
    temperature: env.LLM_TEMPERATURE ? Number(env.LLM_TEMPERATURE) : 0.3,
    maxTokens: env.LLM_MAX_TOKENS ? Number(env.LLM_MAX_TOKENS) : 1500,
    // Fallback only: the per-game UI tier (weak/medium/strong) is passed with
    // every planning/council call and overrides this value. Used for calls that
    // have no game tier (for example report_result).
    reasoningEffort: env.LLM_REASONING_EFFORT !== undefined
      ? String(env.LLM_REASONING_EFFORT).trim().toLowerCase()
      : (env.VCMILORD_LLM_REASONING_EFFORT !== undefined
        ? String(env.VCMILORD_LLM_REASONING_EFFORT).trim().toLowerCase()
        : 'low'),
    // DeepSeek thinking mode. "disabled" sends {"thinking":{"type":"disabled"}}
    // and omits reasoning_effort, so the model returns final content only.
    thinkingMode: String(env.LLM_THINKING ?? '').trim().toLowerCase(),
  };
}

export function tierConfig(tier, { allowStrong = false } = {}) {
  const names = ['weak', 'medium', 'strong', 'none'];
  const name = typeof tier === 'number' ? names[tier] ?? 'medium' : String(tier);

  // Silently clamp a disabled tier so a hand-edited config cannot raise the token
  // budget in a released build.
  if (!allowStrong && !ALLOWED_TIERS.has(name)) {
    return { ...REASONING_TIERS.medium, requestedTier: name, effectiveTier: 'medium' };
  }

  return { ...(REASONING_TIERS[name] ?? REASONING_TIERS.medium), requestedTier: name, effectiveTier: name };
}

/** Rough token estimate: good enough for budget trimming, no tokenizer needed. */
export function estimateTokens(text) {
  if (!text) return 0;
  const str = String(text);
  // Latin text averages ~4 chars/token; CJK is closer to 1.5 chars/token.
  // A blended 3 chars/token keeps the estimate conservative.
  return Math.ceil(str.length / 3);
}

/** Removes the bulkiest optional field until the payload fits the budget. */
export function trimStateToBudget(state, budgetTokens, tier) {
  const cfg = tierConfig(tier);
  const copy = JSON.parse(JSON.stringify(state ?? {}));

  if (cfg.maxObjectEntries === 0) {
    delete copy.visibleObjects;
  } else if (Array.isArray(copy.visibleObjects)) {
    copy.visibleObjects = copy.visibleObjects.slice(0, cfg.maxObjectEntries);
  }

  // Progressively drop detail if the serialized state still exceeds the budget.
  const steps = [
    () => delete copy.visibleObjects,
    () => {
      if (Array.isArray(copy.towns)) {
        copy.towns = copy.towns.map((t) => ({
          id: t.id,
          x: t.x,
          y: t.y,
          name: t.name,
        }));
      }
    },
    () => {
      if (Array.isArray(copy.heroes)) {
        copy.heroes = copy.heroes.map((h) => ({
          id: h.id,
          x: h.x,
          y: h.y,
          level: h.level,
          movementPoints: h.movementPoints,
        }));
      }
    },
  ];

  for (const step of steps) {
    if (estimateTokens(JSON.stringify(copy)) <= budgetTokens) break;
    step();
  }

  return copy;
}

export class LlmClient {
  constructor(config = getConfig()) {
    this.config = config;
  }

  isConfigured() {
    return Boolean(this.config.apiKey);
  }

  /**
   * Runs one chat completion. On a truncated/empty output (for example
   * finish_reason=length after reasoning exhausted max_tokens), retries exactly
   * once with a larger completion budget. This is an infrastructure retry, not
   * an extra strategic planning opportunity.
   */
  async complete(messages, options = {}) {
    const first = await this.requestOnce(messages, options);
    const shouldRetry =
      first.finishReason === 'length' ||
      first.errorCode === 'LLM_OUTPUT_TRUNCATED' ||
      first.errorCode === 'LLM_EMPTY_CONTENT';
    if (!shouldRetry)
      return first;

    const baseMaxTokens = Number(options.maxTokens ?? this.config.maxTokens) || 8192;
    const retryMaxTokens = Math.min(16384, Math.max(8192, baseMaxTokens * 2));
    const retry = await this.requestOnce(messages, { ...options, maxTokens: retryMaxTokens });
    retry.retryCount = 1;
    retry.retryAttempts = [{
      durationMs: first.durationMs,
      usage: first.usage,
      finishReason: first.finishReason,
      error: first.error,
      errorCode: first.errorCode ?? null,
    }];
    return retry;
  }

  /**
   * One HTTP completion attempt. Returns { text, raw, usage, durationMs, error }.
   * `raw` is the full response body text so callers can persist exact evidence.
   */
  async requestOnce(messages, options = {}) {
    const started = Date.now();
    const url = `${this.config.endpoint.replace(/\/$/, '')}/chat/completions`;

    const body = {
      model: options.model ?? this.config.model,
      messages,
      temperature: options.temperature ?? this.config.temperature,
      max_tokens: options.maxTokens ?? this.config.maxTokens,
      stream: false,
    };

    // Reasoning is controlled by the selected provider in models.json, not by
    // the in-game lobby tier (which still controls reflection depth/trimming).
    const thinkingMode = String(this.config.thinkingMode ?? '').trim().toLowerCase();
    if (thinkingMode === 'disabled') {
      body.thinking = { type: 'disabled' };
    } else {
      if (thinkingMode === 'enabled')
        body.thinking = { type: 'enabled' };
      if (this.config.reasoningEffort)
        body.reasoning_effort = this.config.reasoningEffort;
    }

    if (options.jsonMode) body.response_format = { type: 'json_object' };

    try {
      const response = await fetch(url, {
        method: 'POST',
        headers: {
          'content-type': 'application/json',
          ...(this.config.authHeader === 'authorization'
            ? { authorization: `Bearer ${this.config.apiKey}` }
            : { [this.config.authHeader]: this.config.apiKey }),
        },
        body: JSON.stringify(body),
      });

      const raw = await response.text();
      const durationMs = Date.now() - started;

      if (!response.ok) {
        return {
          text: '',
          raw,
          usage: null,
          durationMs,
          finishReason: null,
          errorCode: 'LLM_HTTP_ERROR',
          error: `LLM HTTP ${response.status}: ${raw.slice(0, 400)}`,
        };
      }

      let parsed;
      try {
        parsed = JSON.parse(raw);
      } catch (e) {
        return {
          text: '',
          raw,
          usage: null,
          durationMs,
          finishReason: null,
          errorCode: 'LLM_RESPONSE_INVALID_JSON',
          error: `LLM response is not JSON: ${e.message}`,
        };
      }

      const text = parsed.choices?.[0]?.message?.content ?? '';
      const finishReason = parsed.choices?.[0]?.finish_reason ?? null;
      if (!text) {
        const completionTokens = parsed.usage?.completion_tokens;
        const reasoningTokens = parsed.usage?.completion_tokens_details?.reasoning_tokens;
        const detail = finishReason === 'length'
          ? `finish_reason=length (max_tokens=${body.max_tokens} exhausted; completion_tokens=${completionTokens ?? 'unknown'}, reasoning_tokens=${reasoningTokens ?? 'unknown'})`
          : `finish_reason=${finishReason ?? 'unknown'}`;
        return {
          text: '',
          raw,
          usage: parsed.usage ?? null,
          durationMs,
          finishReason,
          errorCode: finishReason === 'length' ? 'LLM_OUTPUT_TRUNCATED' : 'LLM_EMPTY_CONTENT',
          error: `LLM returned empty content: ${detail}`,
        };
      }
      return { text, raw, usage: parsed.usage ?? null, durationMs, finishReason, error: null };
    } catch (e) {
      return {
        text: '',
        raw: '',
        usage: null,
        durationMs: Date.now() - started,
        finishReason: null,
        errorCode: 'LLM_TRANSPORT_ERROR',
        error: `LLM transport error: ${e.message}`,
      };
    }
  }
}

/** Stable hash of a prompt, handy for correlating logs without storing them twice. */
export function promptHash(text) {
  return createHash('sha256').update(String(text)).digest('hex').slice(0, 16);
}
