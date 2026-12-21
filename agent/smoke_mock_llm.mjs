import assert from 'node:assert/strict';
import { LlmClient, getConfig, tierConfig, trimStateToBudget } from './src/llm.mjs';
import { LordSession } from './src/session.mjs';
import { deriveContextTags } from './src/knowledge.mjs';
import { TASK_TYPES } from './src/schema.mjs';

// --- mock LLM transport: no agent process and no network --------------------
const calls = [];
let mode = 'retry-success';
globalThis.fetch = async (url, init) => {
  const body = JSON.parse(init.body);
  calls.push(body);
  if (mode === 'retry-success' && calls.length === 1) {
    return new Response(JSON.stringify({
      choices: [{ finish_reason: 'length', message: { content: '', reasoning_content: 'thinking' } }],
      usage: { completion_tokens: 4096, completion_tokens_details: { reasoning_tokens: 4096 } },
    }), { status: 200 });
  }
  if (mode === 'retry-fail') {
    return new Response(JSON.stringify({
      choices: [{ finish_reason: 'length', message: { content: '', reasoning_content: 'thinking' } }],
      usage: { completion_tokens: 8192, completion_tokens_details: { reasoning_tokens: 8192 } },
    }), { status: 200 });
  }
  return new Response(JSON.stringify({
    choices: [{ finish_reason: 'stop', message: { content: '{"intent":"ok","tasks":[]}' } }],
    usage: { completion_tokens: 10 },
  }), { status: 200 });
};

const config = getConfig({
  LLM_ENDPOINT: 'https://mock.test',
  LLM_API_KEY: 'mock-key',
  LLM_MODEL: 'mock-model',
  LLM_MAX_TOKENS: '8192',
  LLM_THINKING: 'disabled',
  LLM_REASONING_EFFORT: 'low',
});
const llm = new LlmClient(config);

// thinking disabled is sent, and a length response retries once with a larger budget
const retried = await llm.complete([{ role: 'user', content: 'return JSON' }], { jsonMode: true });
assert.equal(retried.text, '{"intent":"ok","tasks":[]}');
assert.equal(retried.retryCount, 1);
assert.equal(calls[0].thinking?.type, 'disabled');
assert.equal(calls[0].reasoning_effort, undefined);
assert.equal(calls[0].max_tokens, 8192);
assert.equal(calls[1].max_tokens, 16384);
assert.equal(retried.retryAttempts[0].errorCode, 'LLM_OUTPUT_TRUNCATED');

// second truncation is surfaced explicitly
calls.length = 0;
mode = 'retry-fail';
const failed = await llm.complete([{ role: 'user', content: 'x' }], { jsonMode: true });
assert.equal(failed.errorCode, 'LLM_OUTPUT_TRUNCATED');
assert.equal(failed.retryCount, 1);

// tier mapping: NONE disables thinking; LOW enables low effort
assert.equal(tierConfig(3).thinkingMode, 'disabled');
assert.equal(tierConfig(3).reasoningEffort, null);
assert.equal(tierConfig(0).thinkingMode, 'enabled');
assert.equal(tierConfig(0).reasoningEffort, 'low');
assert.equal(tierConfig(1).thinkingMode, 'enabled');
assert.equal(tierConfig(1).reasoningEffort, 'high');
assert.equal(tierConfig(3).includeVisibleObjects, true);
assert.equal(tierConfig(3).maxObjectEntries, 40);
const noneState = trimStateToBudget({ visibleObjects: [{ id: 1 }, { id: 2 }] }, 10000, 3);
assert.equal(noneState.visibleObjects.length, 2, 'NONE tier must keep visible objects');

// --- session validation / fatal classification ------------------------------
const state = {
  turn: 1, day: 1, dayOfWeek: 1, mapWidth: 144, mapHeight: 144,
  heroes: [{ id: 4798, name: 'A' }, { id: 4911, name: 'B' }],
  towns: [{ id: 3320, mageGuildLevel: 1, availableHeroes: [{ id: 5000, name: 'C' }] }],
  mainHeroId: 4798,
  resources: { gold: 5660 }, canRecruitHero: true,
};
const tags = deriveContextTags(state);
assert.ok(tags.includes('hero-recruit'));
assert.ok(tags.includes('main-hero'));
assert.ok(tags.includes('spell-acquisition'));
const lostTags = deriveContextTags({ ...state, mainHeroId: 9999 });
assert.ok(lostTags.includes('main-hero-lost'));
assert.ok(!tags.includes('main-hero-lost'));

const makeSession = (plan, attempt = { error: null, errorCode: null, durationMs: 1, rawText: '{}' }) =>
  new LordSession({
    player: 'blue',
    graph: { invoke: async () => ({ plan, attempts: [attempt] }) },
    llm: { config: { model: 'mock-model' } },
    logger: { event() {}, logCall: async () => null },
    memory: {},
    maxCallsPerTurn: 2,
  });

const validPlan = {
  intent: 'recruit a teacher',
  mainHeroId: 4911,
  tasks: [{
    taskId: 't1', taskType: 'recruit_hero', townId: 3320,
    choices: [{ need: 'spell_teacher', requiredSkillId: 34, requiredSpellId: 38 }, { need: 'skip', reason: 'save_for_city_hall' }],
  }],
};
const s1 = makeSession(validPlan);
s1.beginTurn({ turn: 1, day: 1, state, tier: 3 });
const ok = await s1.planTurn({ reason: 'plan_turn', tier: 3 });
assert.equal(ok.error, null);
assert.equal(ok.mainHeroId, 4911);
assert.equal(ok.tasks[0].taskType, 'recruit_hero');
assert.equal(ok.tasks[0].heroId, 4798); // missing town-task heroId normalized

// A new game can restart at turn 1 with the same numeric turn/day. gameId must
// reset the agent's per-turn call budget instead of carrying the old game's calls.
const gameA = { ...state, gameId: 'game-A' };
const gameB = { ...state, gameId: 'game-B' };
const resetProbe = makeSession(validPlan);
resetProbe.beginTurn({ turn: 1, day: 1, state: gameA, tier: 3 });
await resetProbe.planTurn({ reason: 'plan_turn', tier: 3 });
resetProbe.beginTurn({ turn: 1, day: 1, state: gameA, tier: 3 });
await resetProbe.planTurn({ reason: 'plan_turn', tier: 3 });
resetProbe.beginTurn({ turn: 1, day: 1, state: gameA, tier: 3 });
const exhausted = await resetProbe.planTurn({ reason: 'plan_turn', tier: 3 });
assert.equal(exhausted.errorCode, 'BUDGET_EXHAUSTED');
resetProbe.beginTurn({ turn: 1, day: 1, state: gameB, tier: 3 });
assert.equal(resetProbe.callsThisTurn, 0);
const afterReset = await resetProbe.planTurn({ reason: 'plan_turn', tier: 3 });
assert.equal(afterReset.errorCode, undefined);

// An out-of-bounds coordinate is rejected inside the agent, then repaired once
// without consuming another normal planning opportunity.
let validationRepairCalls = 0;
const invalidCoordinatePlan = {
  intent: 'bad coordinate', mainHeroId: 4798,
  tasks: [{ taskId: 't1', heroId: 4798, taskType: 'explore', targetX: 9, targetY: 110, targetZ: 0 }],
};
const repairSession = new LordSession({
  player: 'blue',
  graph: {
    invoke: async () => {
      validationRepairCalls += 1;
      return {
        plan: validationRepairCalls === 1 ? invalidCoordinatePlan : validPlan,
        attempts: [{ error: null, errorCode: null, durationMs: 1, rawText: '{}' }],
      };
    },
  },
  llm: { config: { model: 'mock-model' } },
  logger: { event() {}, logCall: async () => null },
  memory: {},
  maxCallsPerTurn: 2,
});
repairSession.beginTurn({ turn: 1, day: 1, state: { ...state, gameId: 'repair-game', mapWidth: 108, mapHeight: 108, mapLevels: 1 }, tier: 3 });
const repaired = await repairSession.planTurn({ reason: 'plan_turn', tier: 3 });
assert.equal(repaired.error, null);
assert.equal(validationRepairCalls, 2); // one invalid response + one correction retry
assert.equal(repairSession.callsThisTurn, 1); // retry is not a normal planning call

const badMain = makeSession({ intent: 'bad', mainHeroId: 99999, tasks: [] });
badMain.beginTurn({ turn: 1, day: 1, state, tier: 3 });
const bad = await badMain.planTurn({ reason: 'plan_turn', tier: 3 });
assert.equal(bad.fatal, true);
assert.equal(bad.validationRejected, true);

const missing = makeSession(null, {
  error: 'LLM returned empty content: finish_reason=length (max_tokens=16384 exhausted)',
  errorCode: 'LLM_OUTPUT_TRUNCATED', durationMs: 1, rawText: '',
});
missing.beginTurn({ turn: 1, day: 1, state, tier: 3 });
const miss = await missing.planTurn({ reason: 'plan_turn', tier: 3 });
assert.equal(miss.fatal, true);
assert.equal(miss.errorCode, 'LLM_OUTPUT_TRUNCATED');

for (const taskType of ['teach_spell', 'learn_spell', 'transfer_scroll', 'defend_town', 'gather_army', 'upgrade_creatures'])
  assert.ok(TASK_TYPES.includes(taskType), `missing task type ${taskType}`);

console.log('mock-llm smoke: PASS');
