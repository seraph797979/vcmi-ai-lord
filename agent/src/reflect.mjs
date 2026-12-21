/**
 * Post-game reflection and scoring, following the Voyager (MineDojo) pattern:
 * collect the trajectory, evaluate the outcome, have the LLM critique what went
 * right/wrong, attach a quantitative score to each behaviour, and write the
 * distilled lessons into long-term memory.
 *
 * VCMI-specific adaptation: rewards are delayed over many turns instead of being
 * immediate, and information is partial because of the fog of war. So the critique
 * prompt must be told what the player could not have known at the time, otherwise
 * the model blames the lord for information it never had.
 */

/** The dimensions we score. Deliberately behavioural, not per-action. */
export const SCORE_DIMENSIONS = [
  { key: 'economy', label: 'Economy rhythm: town income, mine coverage, upgrade timing' },
  { key: 'exploration', label: 'Exploration efficiency: fog uncovered per turn spent' },
  { key: 'army', label: 'Army concentration and troop preservation' },
  { key: 'timing', label: 'Timing windows: weekly growth, travel time, opportunity cost' },
  { key: 'risk', label: 'Risk management: avoided unwinnable fights, protected towns' },
];

export const REFLECTION_PROMPT = [
  'You are reviewing one finished Heroes III match to extract reusable experience.',
  '',
  'You will receive a compact trajectory: the per-turn high-level summaries and the final outcome.',
  'Score each dimension from -1.0 (clearly harmful) to 1.0 (clearly beneficial).',
  'Judge decisions using only what the lord could see at that moment; information that was hidden by fog of war must never count as a mistake.',
  'Rewards in this game are delayed: an early economy decision may only pay off many turns later. Attribute accordingly.',
  '',
  'Reply with JSON only:',
  '{"lessons":[',
  '  {"tags":["economy"],"summary":"<one sentence reusable lesson>","outcome":"success|mistake|missed_opportunity","weight":<-1.0..1.0>}',
  '],',
  ' "scores":{"economy":<number>,"exploration":<number>,"army":<number>,"timing":<number>,"risk":<number>}}',
].join('\n');

/** Builds the user message describing the finished match. */
export function buildTrajectoryMessage({ player, outcome, turns, finalState }) {
  const parts = [
    `Player ${player} finished the match with outcome: ${outcome}.`,
    '',
    'Per-turn summaries:',
  ];

  for (const t of turns ?? []) {
    parts.push(
      `- turn ${t.turn}: intent="${t.intent ?? ''}" tasks=${t.taskCount ?? 0}` +
        (t.note ? ` note="${t.note}"` : '')
    );
  }

  if (finalState) {
    parts.push('');
    parts.push('Final visible state:');
    parts.push(JSON.stringify(finalState).slice(0, 4000));
  }

  parts.push('');
  parts.push('Scoring dimensions:');
  for (const d of SCORE_DIMENSIONS) parts.push(`- ${d.key}: ${d.label}`);

  return parts.join('\n');
}

/** Clamps a raw weight into the legal range and rounds it for readability. */
export function normalizeWeight(value) {
  const n = Number(value);
  if (!Number.isFinite(n)) return 0;
  return Math.round(Math.max(-1, Math.min(1, n)) * 100) / 100;
}

/**
 * Parses a reflection reply into lessons plus scores.
 * Returns { ok, lessons, scores, error } — never throws.
 */
export function parseReflection(text) {
  if (!text) return { ok: false, lessons: [], scores: {}, error: 'empty reflection reply' };

  let parsed;
  try {
    parsed = JSON.parse(text);
  } catch (e) {
    return { ok: false, lessons: [], scores: {}, error: `reflection is not JSON: ${e.message}` };
  }

  const lessons = Array.isArray(parsed.lessons)
    ? parsed.lessons
        .filter((l) => l && typeof l.summary === 'string' && l.summary.length > 0)
        .map((l) => ({
          tags: Array.isArray(l.tags) ? l.tags.filter((t) => typeof t === 'string') : [],
          summary: l.summary,
          outcome: ['success', 'mistake', 'missed_opportunity'].includes(l.outcome)
            ? l.outcome
            : 'unknown',
          weight: normalizeWeight(l.weight),
        }))
    : [];

  const scores = {};
  for (const d of SCORE_DIMENSIONS) {
    scores[d.key] = normalizeWeight(parsed.scores?.[d.key]);
  }

  return { ok: true, lessons, scores, error: null };
}

/**
 * Applies score deltas to strategy weights. Positive scores raise a strategy's
 * retrieval priority, negative ones lower it; decay keeps any single hot streak
 * from freezing the ranking forever.
 */
export function adjustWeights(currentWeights, scores, { decay = 0.98, learningRate = 0.5 } = {}) {
  const next = { ...currentWeights };
  for (const [key, value] of Object.entries(next)) {
    next[key] = normalizeWeight((Number(value) || 0) * decay);
  }
  for (const [key, score] of Object.entries(scores ?? {})) {
    const base = Number(next[key]) || 0;
    next[key] = normalizeWeight(base + (Number(score) || 0) * learningRate);
  }
  return next;
}
