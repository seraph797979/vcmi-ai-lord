// Launches the agent and keeps its stdout/stderr in one size-capped file.
// The launcher used to start `node src\server.mjs` in a minimized console,
// so any agent-side crash vanished when that console was closed.
import { spawn } from 'node:child_process';
import { appendFileSync, existsSync, mkdirSync, statSync, truncateSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const agentDir = resolve(here, '..');
const logDir = resolve(agentDir, '..', 'userdata', 'logs');
const logPath = join(logDir, 'vcmilord-agent.log');
const MAX_BYTES = Number(process.env.VCMILORD_AGENT_LOG_MAX_BYTES || 5 * 1024 * 1024);

mkdirSync(logDir, { recursive: true });
let size = existsSync(logPath) ? statSync(logPath).size : 0;
if (size > MAX_BYTES)
{
	truncateSync(logPath, 0);
	size = 0;
}

function append(data)
{
	let buffer = Buffer.isBuffer(data) ? data : Buffer.from(String(data));
	if (size + buffer.length > MAX_BYTES)
	{
		truncateSync(logPath, 0);
		size = 0;
		if (buffer.length > MAX_BYTES)
			buffer = buffer.subarray(buffer.length - MAX_BYTES);
	}
	appendFileSync(logPath, buffer);
	size += buffer.length;
}

append(`[${new Date().toISOString()}] [wrapper] starting agent, max log bytes=${MAX_BYTES}\n`);

const child = spawn(process.execPath, [join(here, 'server.mjs')], {
	cwd: agentDir,
	env: process.env,
	stdio: ['ignore', 'pipe', 'pipe'],
});

child.stdout.on('data', append);
child.stderr.on('data', append);
child.on('error', error => {
	append(`[${new Date().toISOString()}] [wrapper] failed to start agent: ${error.stack || error}\n`);
	process.exitCode = 1;
});
child.on('close', (code, signal) => {
	append(`[${new Date().toISOString()}] [wrapper] agent exited code=${code} signal=${signal}\n`);
	if (process.exitCode === undefined)
		process.exitCode = code ?? 1;
});
