/**
 * Knowledge layer: strategic axioms (always in the system prompt) plus the
 * on-demand strategy pack (requirements §6.2 / §6.4).
 *
 * The strategy pack is deliberately retrieved, not injected: the lord's context
 * budget is small (20K by default) and dumping all sixty candidate strategies
 * would crowd out the actual game state.
 */
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const knowledgeDir = join(here, '..', 'knowledge');

function loadJson(name) {
  return JSON.parse(readFileSync(join(knowledgeDir, name), 'utf8'));
}

let axiomsCache = null;
let strategyCache = null;

export function getAxioms() {
  if (!axiomsCache) axiomsCache = loadJson('axioms.json').axioms;
  return axiomsCache;
}

export function getStrategyPack() {
  if (!strategyCache) strategyCache = loadJson('strategy-pack.json').entries;
  return strategyCache;
}

/** Derives scene tags from a state snapshot so retrieval prefers relevant entries. */
export function deriveContextTags(state) {
  const tags = new Set();
  if (!state) return [];

  if (state.turn !== undefined && state.turn <= 7) tags.add('early-game');
  if (state.turn !== undefined && state.turn > 7 && state.turn <= 28) tags.add('early');

  if (state.exiled) tags.add('exile');

  const towns = Array.isArray(state.towns) ? state.towns : [];
  if (towns.length === 0) tags.add('exile');
  if (towns.some((t) => t.hasFort === false)) tags.add('building');
  if (state.canRecruitHero === true || towns.some((t) => Array.isArray(t.availableHeroes) && t.availableHeroes.length > 0))
    tags.add('hero-recruit');
  if (typeof state.mainHeroId === 'number' && state.mainHeroId >= 0)
    tags.add('main-hero');
  if (towns.some((t) => t.mageGuildLevel !== undefined))
    tags.add('spell-acquisition');

  const heroes = Array.isArray(state.heroes) ? state.heroes : [];
  if (heroes.length > 1) tags.add('army');

  // The saved mainHeroId survives its hero's death. That distinction matters:
  // a dead main hero may be available in a tavern and is worth an advisory look.
  const heroIds = new Set(heroes.map((hero) => hero && hero.id));
  if (typeof state.mainHeroId === 'number' && state.mainHeroId >= 0 && !heroIds.has(state.mainHeroId))
    tags.add('main-hero-lost');

  // Resources matter for economy advice.
  const gold = state.resources?.gold;
  if (typeof gold === 'number' && gold >= 1500) tags.add('economy');

  if (typeof state.dayOfWeek === 'number' && state.dayOfWeek >= 6) tags.add('timing');

  return [...tags];
}

/**
 * Returns strategy suggestions relevant to `contextTag` (a scene tag) or to a
 * snapshot when a state object is given.
 *
 * Ranking matters more than it looks: with 120 entries and only ~5 slots, a sort
 * that falls back to array order makes every newly added entry invisible. Ties on
 * tag hits are broken by explicit axis scores (phase match, applicability, tag
 * specificity) and then by entry id for a stable, reproducible order.
 */
export function retrieveStrategySuggestions(contextTag, state, limit = 8) {
  const pack = getStrategyPack();
  const wanted = new Set();

  if (typeof contextTag === 'string' && contextTag.length > 0) wanted.add(contextTag);

  if (state) {
    for (const tag of deriveContextTags(state)) wanted.add(tag);
  }

  const statePhase = phaseOf(state);

  const scored = pack
    .map((entry) => {
      let score = 0;
      for (const tag of entry.tags ?? []) if (wanted.has(tag)) score += 2;

      // A phase match is a strong signal: advice for the first week is noise in
      // the late game and vice versa.
      if (statePhase && Array.isArray(entry.phase) && entry.phase.includes(statePhase)) score += 3;

      // The more specific an entry's tag set is, the less it is generic filler.
      if (Array.isArray(entry.tags) && entry.tags.length === 1 && wanted.has(entry.tags[0])) score += 1;

      const applicable = entry.applicable ?? {};
      if (applicable.exiled === true && state?.exiled === true) score += 3;
      if (applicable.mainHeroLost === true && wanted.has('main-hero-lost')) score += 10;
      if (applicable.underThreat === true && state?.underThreat === true) score += 3;
      if (applicable.hasSecondaryHero === true && (state?.heroes?.length ?? 0) > 1) score += 2;
      if (
        Array.isArray(applicable.dayOfWeek) &&
        typeof state?.dayOfWeek === 'number' &&
        applicable.dayOfWeek.includes(state.dayOfWeek)
      ) {
        score += 3;
      }

      return { entry, score };
    })
    .filter((x) => x.score > 0)
    .sort((a, b) => b.score - a.score || a.entry.id.localeCompare(b.entry.id))
    .slice(0, limit)
    .map((x) => ({
      id: x.entry.id,
      tags: x.entry.tags,
      situation: x.entry.situation,
      proposal: x.entry.proposal,
      reason: x.entry.reason,
      risk: x.entry.risk,
      counter: x.entry.counter,
      score: x.score,
    }));

  return scored;
}

/** Maps the turn number onto the phase vocabulary used by the pack. */
function phaseOf(state) {
  const turn = state?.turn;
  if (typeof turn !== 'number') return null;
  if (turn >= 1 && turn <= 7) return 'first-week';
  if (turn <= 28) return 'early';
  if (turn <= 56) return 'mid';
  return 'late';
}

/** Cold-topic rule lookup (requirements §6.5). Kept small and explicit. */
export function queryRule(topic) {
  const rules = {
    teleport: 'Monoliths and Subterranean Gates move an army instantly between fixed points. One-way monoliths have no return path.',
    movement: "A hero's movement points refill at the start of the owner's turn and depend on the slowest stack and logistics skills.",
    weekly_growth: 'Towns and external dwellings refresh their available creatures every Monday.',
    mine_output: 'A captured mine produces its resource at the start of the owner\'s next turn.',
    exile: 'A player with no towns is exiled; failing to capture a town within the grace period ends the game for that player.',
  };

  const key = String(topic ?? '').toLowerCase();
  for (const [name, text] of Object.entries(rules)) {
    if (key.includes(name)) return { topic: name, text };
  }
  return { topic: key, text: null };
}
