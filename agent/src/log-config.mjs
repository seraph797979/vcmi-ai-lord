/**
 * Service logging switches.
 *
 * Both switches live in agent/.env:
 *   VCMILORD_LOG_CONSOLE = 1|0  (detailed service-window logging)
 *   VCMILORD_LOG_FILE    = 1|0  (full per-call JSONL under userdata/llm-logs)
 *
 * They default to enabled for development/testing and can be turned off
 * independently for a release build.
 */
export function parseEnvBool(value, fallback = true) {
  if (value === undefined || value === null || value === '')
    return fallback;
  const normalized = String(value).trim().toLowerCase();
  if (['1', 'true', 'yes', 'on'].includes(normalized))
    return true;
  if (['0', 'false', 'no', 'off'].includes(normalized))
    return false;
  return fallback;
}

export function getLogConfig(env = process.env) {
  return {
    console: parseEnvBool(env.VCMILORD_LOG_CONSOLE, true),
    file: parseEnvBool(env.VCMILORD_LOG_FILE, true),
  };
}

export function createConsoleLogger({ enabled = getLogConfig().console, scope = 'vcmilord' } = {}) {
  const write = (level, message, data) => {
    if (!enabled)
      return;
    const timestamp = new Date().toISOString();
    let suffix = '';
    if (data !== undefined) {
      try {
        suffix = `\n${typeof data === 'string' ? data : JSON.stringify(data)}`;
      } catch {
        suffix = `\n${String(data)}`;
      }
    }
    console.error(`[${timestamp}] [${scope}] ${level} ${message}${suffix}`);
  };

  return {
    enabled,
    debug: (message, data) => write('DEBUG', message, data),
    info: (message, data) => write('INFO', message, data),
    warn: (message, data) => write('WARN', message, data),
    error: (message, data) => write('ERROR', message, data),
  };
}
