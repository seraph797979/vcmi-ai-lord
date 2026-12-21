/**
 * Lord reasoning graph.
 *
 * Shape: observe -> think -> (reflect -> think)* -> emitPlan
 *
 * Why a graph rather than one prompt: the lord needs a bounded reflection loop
 * where a rejected plan is fed back verbatim so the model can repair it. The
 * number of reflection passes is governed by the reasoning tier, and the whole
 * turn stays inside the per-turn call budget enforced by the session.
 */
import { StateGraph, Annotation, START, END } from '@langchain/langgraph';
import { getAxioms, retrieveStrategySuggestions } from './knowledge.mjs';
import { trimStateToBudget, tierConfig, estimateTokens } from './llm.mjs';

const LordState = Annotation.Root({
  /** Fog-filtered snapshot from the executor. */
  state: Annotation({ reducer: (_, b) => b, default: () => ({}) }),
  turn: Annotation({ reducer: (_, b) => b, default: () => 0 }),
  tier: Annotation({ reducer: (_, b) => b, default: () => 1 }),
  contextLimit: Annotation({ reducer: (_, b) => b, default: () => 20000 }),
  planAttempt: Annotation({ reducer: (_, b) => b, default: () => null }),
  maxCallsPerTurn: Annotation({ reducer: (_, b) => b, default: () => 2 }),
  importantReport: Annotation({ reducer: (_, b) => b, default: () => false }),
  importantReportExempt: Annotation({ reducer: (_, b) => b, default: () => false }),
  stopReason: Annotation({ reducer: (_, b) => b, default: () => null }),
  stoppedTaskId: Annotation({ reducer: (_, b) => b, default: () => null }),
  /** Text from council meetings (lord/alliance) to guide the final plan. */
  councilContext: Annotation({ reducer: (_, b) => b, default: () => null }),
  /** Validation error from a previous attempt, used for one correction retry. */
  validationError: Annotation({ reducer: (_, b) => b, default: () => null }),
  /** Strategy suggestions retrieved for this turn. */
  suggestions: Annotation({ reducer: (_, b) => b, default: () => [] }),
  /** Messages accumulated for the current attempt. */
  messages: Annotation({ reducer: (_, b) => b, default: () => [] }),
  /** Raw model text of the latest attempt. */
  rawText: Annotation({ reducer: (_, b) => b, default: () => '' }),
  /** Parsed plan, or null. */
  plan: Annotation({ reducer: (_, b) => b, default: () => null }),
  /** Validation outcome of the latest attempt. */
  validation: Annotation({ reducer: (_, b) => b, default: () => null }),
  /** Reflection counter. */
  reflections: Annotation({ reducer: (_, b) => b, default: () => 0 }),
  /** Every attempt, for logging. */
  attempts: Annotation({ reducer: (a, b) => [...a, ...b], default: () => [] }),
});

function systemPrompt() {
  return [
    'You are the lord of one faction in a Heroes of Might and Magic III match run on the VCMI engine.',
    'You decide strategy only. A separate executor handles pathfinding, movement, combat and rules; never describe single-tile moves or battle actions.',
    '',
    'Strategic axioms:',
    ...getAxioms().map((a) => `- ${a}`),
    '',
    'You receive a fog-filtered view: anything not in it is genuinely unknown to you. Do not assume the existence of unseen objects, heroes or towns.',
    '',
    'Respond with JSON only, shaped as:',
    '{"intent": "<one short sentence describing your plan>",',
    ' "mainHeroId": <optional number: designate or change the main hero>,',
    ' "tasks": [',
    '   {"taskId":"t1","heroId":<number>,"taskType":"explore|explore_and_gather|move_and_hold|capture_mine|build_town|recruit_creature|retreat_to_town|visit_object|recruit_hero|teach_spell|learn_spell|transfer_scroll|defend_town|gather_army|upgrade_creatures",',
    '    "targetX":<number>,"targetY":<number>,"targetZ":0,',
    '    "reserveMovement":<number>,',
    '    "stopConditions":["reach_target","move_points_exhausted","spot_strong_enemy","discover_town","blocked_terrain"],',
    '    "onStop":"pause_and_report|local_fallback|retreat_to_town",',
    '    "townId":<number, required for build_town/recruit_creature>,',
    '    "targetId":<number, building/creature/object id when relevant>}',
    ' ]}',
    '',
    'Rules:',
    '- capture_mine and visit_object must set targetId to the id of a visible object from the state.',
    '- build_town must set targetId to a building id from the town buildableBuildings list; recruit_creature must set targetId to a creature id from the town recruitableCreatures list.',
    '- Every task, including build_town, recruit_creature and recruit_hero, must carry heroId. For town tasks use the id of any hero you own (the hero does not have to travel).',
    '- teach_spell: heroId=student, targetId=teacher, spellId optional; both heroes need a spellbook; executor uses the original hero exchange window once for Scholar learning and transfers no items.',
    '- learn_spell: heroId=learner, townId=mage guild town, spellId optional; executor moves the hero into town. Wisdom requirement: spell levels 1-3 Basic, 4 Advanced, 5 Expert. Entering town + sufficient Wisdom is treated as learned without inspecting the spellbook. If the learner lacks a spellbook, executor buys the normal hero spellbook via original buyArtifact (needs mage guild and 500 gold); fails visibly otherwise.',
    '- transfer_scroll: heroId=source, targetId=destination, spellId=target scroll spell required; both heroes need a spellbook; executor may spend movement to meet outside town and use the original hero exchange window to move only that scroll.',
    '- defend_town: heroId=defender, townId=town to protect; executor delegates to the native DefenceBehavior/DefendTown task.',
    '- gather_army / upgrade_creatures: heroId=acting hero; executor delegates to the native GatherArmyBehavior helper.',
    '- recruit_hero requires townId and an ordered choices array. The executor tries choices in order: first matching availableHeroes candidate wins; if none, next choice; need="skip" means do not recruit (use reason save_for_city_hall|save_for_capitol|save_for_mage_guild|save_for_army|no_extra_hero|other). Do not target a town when both visitingHeroId and garrisonHeroId are set; native recruitment cannot free the visiting slot in that state.',
    '- recruit_hero choice fields: need, heroName?, classType?(might|magic), factionId?, requiredSkillId?, requiredSpellId?, resourceType?(gold|mercury|sulfur|crystal|gems). Use ids from availableHeroes. Needs include any, early_clear, main_core, resource_producer, spell_teacher, starting_spell, spell_specialty, hero_specialty, skill_carrier, named_hero, scout, defender, economy, skip.',
    '- Research: startingSpells are only actual starting spells (no Town Portal/Fly/Dimension Door starts). Town Portal and Fly/Dimension Door come from random mage guilds (Wisdom Advanced/Expert) or scrolls/tomes. Scholar can teach up to Expert level 4 spells only; 5th-level spells (Fly, Dimension Door) cannot be taught by Scholar.',
    '- taskType must be exactly one of the listed enum values; free text is rejected.',
    '- Use only hero ids and town ids present in the state. Do not assign explore/explore_and_gather/move tasks to heroes with movementPoints <= 0; they cannot act this turn.',
    '- mainHeroId is optional; if provided it must be an owned hero id. It designates/changes the faction main hero for this turn and future turns.',
    '- Only choose build_town targets with canBuildNow=true. Do not request a second build in the same town on the same turn (CANT_BUILD_TODAY), and do not request CAPITOL when buildState=HAVE_CAPITAL. If buildState is not ALLOWED, pick another building/town or save resources.',
    '- Coordinates must be inside the map bounds.',
    '- explore may omit targetX/targetY; the executor then uses the original ExplorationBehavior to select a reachable frontier. Prefer provided exploreTargets when available; an explicitly provided unreachable target fails normally and is reported back, without silently switching targets.',
    '- explore_and_gather: heroId only; no target coordinates. The executor runs the original CaptureObjectsBehavior and ExplorationBehavior in a loop, spending movement until exhausted or stopped. Set allowBattles=false to skip guarded captures (default true); reserveMovement is respected. Use this for day-to-day expansion instead of raw explore coordinates.',
    '- explore_and_gather may include an ordered options array as pre-approved fallbacks: [{"action":"explore_and_gather","allowBattles":false},{"action":"explore"},{"action":"capture_mine","targetId":976},{"action":"visit_object","targetId":1336},{"action":"defend_town","townId":1074},{"action":"gather_army"},{"action":"upgrade_creatures"},{"action":"hold"}]. The executor consumes options in order while the hero has movement left; each option uses the original behavior. Use hold as the final no-op fallback.',
    '- For a known visible resource/mine/artifact, prefer capture_mine/visit_object with its targetId over explore_and_gather.',
    '- Prefer few, purposeful tasks over many small ones.',
    '- You may be told a previous plan was rejected. In that case fix it and reply with a corrected plan.',
    '- Previous task execution failures are included in the state as lastTaskFailures. Do not blindly repeat a failed task; inspect the reason and choose a different action or a corrected task.',
  ].join('\n');
}

/** Exported for council bots, which need the same task schema and axioms. */
export function buildLordSystemPrompt(roleLine) {
  const base = systemPrompt();
  if (!roleLine)
    return base;
  const lines = base.split('\n');
  lines[0] = roleLine;
  return lines.join('\n');
}

function buildUserMessage(state, suggestions, contextLimit, tier, planAttempt, maxCallsPerTurn, importantReport, importantReportExempt, stopReason, stoppedTaskId, councilContext, validationError) {
  const trimmed = trimStateToBudget(state, Math.max(2000, contextLimit - 2000), tier);

  const parts = [
    `Turn ${state.turn ?? 0}, day ${state.day ?? 0}, week ${state.week ?? 0}, day of week ${state.dayOfWeek ?? 0}.`,
  ];
  if (state.mapWidth && state.mapHeight) {
    const levels = state.mapLevels ?? 1;
    parts.push(`Map size: width=${state.mapWidth}, height=${state.mapHeight}, levels=${levels}; valid coordinates: x 0..${state.mapWidth - 1}, y 0..${state.mapHeight - 1}, z 0..${levels - 1}.`);
  }
  const exploreTargets = Array.isArray(state.exploreTargets) ? state.exploreTargets : [];
  if (exploreTargets.length > 0) {
    parts.push('Explore candidates from the original ExplorationHelper (optional; prefer these for explore):');
    for (const target of exploreTargets) {
      parts.push(`- heroId=${target.heroId} x=${target.x} y=${target.y} z=${target.z}`);
    }
  }
  if (importantReportExempt) {
    parts.push('This is an important-event report after both normal planning opportunities this turn were used. It does not consume a normal planning opportunity.');
  } else if (planAttempt !== null && planAttempt !== undefined && maxCallsPerTurn) {
    if (planAttempt < maxCallsPerTurn) {
      const remaining = maxCallsPerTurn - planAttempt;
      parts.push(`This is planning opportunity ${planAttempt} of ${maxCallsPerTurn} for this turn. You have exactly ${remaining} more planning ${remaining === 1 ? 'opportunity' : 'opportunities'} after this one; make the plan count.`);
    } else {
      parts.push(`This is planning opportunity ${planAttempt} of ${maxCallsPerTurn}. If no major discovery is reported afterward, this is your last strategic planning opportunity this turn and no further planning call will follow.`);
    }
    if (importantReport) parts.push('This plan is responding to an important event report.');
  }
  if (stopReason) {
    parts.push(`Hero report${stoppedTaskId ? ` (after task ${stoppedTaskId})` : ''}: ${stopReason}`);
  }
  if (validationError) {
    parts.push(`Previous plan was rejected by validation: ${validationError}. Reply with a corrected valid JSON plan.`);
  }
  const lastTaskFailures = Array.isArray(state.lastTaskFailures) ? state.lastTaskFailures : [];
  if (lastTaskFailures.length > 0) {
    parts.push('', 'Previous task execution failures (do not blindly repeat the same task):');
    for (const failure of lastTaskFailures) parts.push(`- ${failure}`);
  }
  if (councilContext) {
    parts.push('', 'Council meeting context (use it when producing the final plan):', councilContext);
  }
  parts.push('', 'Current state (fog-filtered):');

  // Heroes and towns are the core of every decision, so they go in readable form.
  const heroes = Array.isArray(trimmed.heroes) ? trimmed.heroes : [];
  if (heroes.length > 0) {
    parts.push('Heroes:');
    for (const h of heroes) {
      parts.push(
        `- id=${h.id} at (${h.x},${h.y}) level=${h.level ?? '?'} mp=${h.movementPoints ?? '?'} ` +
          `attack=${h.attack ?? '?'} defense=${h.defense ?? '?'} power=${h.power ?? '?'} knowledge=${h.knowledge ?? '?'}`
      );
    }
  }
  if (typeof state.mainHeroId === 'number' && state.mainHeroId >= 0) {
    const main = heroes.find((h) => h.id === state.mainHeroId);
    parts.push(`Previous main hero: id=${state.mainHeroId}${main?.name ? ` name="${main.name}"` : ''}. Keep it or set mainHeroId to change it.`);
  } else {
    parts.push('No main hero has been designated yet. Optionally set mainHeroId to an owned hero id.');
  }

  const towns = Array.isArray(trimmed.towns) ? trimmed.towns : [];
  if (towns.length > 0) {
    parts.push('Towns:');
    for (const t of towns) {
      parts.push(
        `- id=${t.id} at (${t.x},${t.y}) name="${t.name ?? ''}"` +
          (t.hasFort === undefined ? '' : ` fort=${t.hasFort}`) +
          (t.hasCapitol === undefined ? '' : ` capitol=${t.hasCapitol}`) +
          (t.visitingHeroId === undefined ? '' : ` visiting=${t.visitingHeroId}`) +
          (t.garrisonHeroId === undefined ? '' : ` garrison=${t.garrisonHeroId}`)
      );
      for (const b of t.buildableBuildings ?? []) {
        parts.push(
          `  buildable building id=${b.id} name="${b.name ?? ''}" cost=${JSON.stringify(b.cost ?? {})} affordable=${b.affordable} canBuildNow=${b.canBuildNow} buildState=${b.buildState ?? ''} (targetId for build_town, townId=${t.id})`
        );
      }
      for (const c of t.recruitableCreatures ?? []) {
        parts.push(
          `  recruitable creature id=${c.id} name="${c.name ?? ''}" available=${c.available} cost=${JSON.stringify(c.cost ?? {})} affordable=${c.affordable} (targetId for recruit_creature, townId=${t.id})`
        );
      }
      for (const h of t.availableHeroes ?? []) {
        const skills = (h.startingSkills ?? []).map((s) => `${s.name ?? s.id}(${s.id})@${s.level}`).join(',') || 'none';
        const spells = (h.startingSpells ?? []).map((s) => `${s.name ?? s.id}(${s.id})`).join(',') || 'none';
        parts.push(
          `  available hero id=${h.id} name="${h.name ?? ''}" class=${h.classType ?? '?'}/${h.className ?? ''} ` +
            `faction=${h.factionId ?? '?'} atk=${h.attack ?? '?'} def=${h.defense ?? '?'} pow=${h.power ?? '?'} know=${h.knowledge ?? '?'} ` +
            `spellBook=${h.spellBook ?? false} hireCost=${h.hireCost ?? '?'} canAfford=${h.canAfford ?? '?'} ` +
            `specialty=${h.specialty?.kind ?? '?'}:${h.specialty?.name ?? ''}` +
            `${h.specialty?.targetId !== undefined ? ` target=${h.specialty.targetId}:${h.specialty.targetName ?? ''}` : ''}` +
            `${h.specialty?.resourceType ? ` resource=${h.specialty.resourceType}` : ''} ` +
            `startingSkills=[${skills}] startingSpells=[${spells}] (recruit_hero/townId=${t.id})`
        );
      }
    }
  } else {
    parts.push('Towns: none — you are exiled, the only legal goal is to capture a town.');
  }

  if (trimmed.resources) {
    parts.push(`Resources: ${JSON.stringify(trimmed.resources)}`);
  }

  if (Array.isArray(trimmed.visibleObjects) && trimmed.visibleObjects.length > 0) {
    parts.push('Visible objects:');
    for (const o of trimmed.visibleObjects) {
      parts.push(`- id=${o.id} ${o.type} at (${o.x},${o.y})`);
    }
  }

  if (suggestions.length > 0) {
    parts.push('');
    parts.push('Strategy suggestions (advisory, you may ignore them):');
    for (const s of suggestions) {
      // Each line carries the full reasoning so the model can weigh the advice
      // instead of applying it blindly.
      parts.push(
        `- [${s.id}] when: ${s.situation}\n  do: ${s.proposal}\n  why: ${s.reason}\n  risk: ${s.risk}\n  unless: ${s.counter}`
      );
    }
  }

  const text = parts.join('\n');

  // Final guard: if still oversized, fall back to compact JSON only.
  if (estimateTokens(text) > contextLimit - 1000) {
    return `Turn ${state.turn ?? 0}. Compact state:\n${JSON.stringify(trimmed)}`;
  }

  return text;
}

/**
 * Builds the graph for one LLM client. The client is injected so this module
 * stays testable without network access.
 */
export function createLordGraph(llmClient) {
  const observe = (s) => {
    // More slots for stronger tiers: the pack is large and the useful advice is
    // phase specific, so higher reasoning tiers get a wider advisory shortlist.
    const suggestionLimit = tierConfig(s.tier).maxReflections >= 2 ? 10 : 6;
    const suggestions = retrieveStrategySuggestions(null, s.state, suggestionLimit);
    const userText = buildUserMessage(
      s.state,
      suggestions,
      s.contextLimit,
      s.tier,
      s.planAttempt,
      s.maxCallsPerTurn,
      s.importantReport,
      s.importantReportExempt,
      s.stopReason,
      s.stoppedTaskId,
      s.councilContext,
      s.validationError
    );
    return {
      suggestions,
      messages: [
        { role: 'system', content: systemPrompt() },
        { role: 'user', content: userText },
      ],
    };
  };

  const think = async (s) => {
    const cfg = tierConfig(s.tier);
    const reply = await llmClient.complete(s.messages, {
      jsonMode: true,
      thinkingMode: cfg.thinkingMode,
      reasoningEffort: cfg.reasoningEffort,
    });

    let plan = null;
    let parseError = null;
    if (!reply.error && reply.text) {
      try {
        plan = JSON.parse(reply.text);
      } catch (e) {
        parseError = `model returned non-JSON: ${e.message}`;
      }
    }

    return {
      rawText: reply.text,
      plan,
      validation: reply.error ? { ok: false, code: 'LLM_ERROR', message: reply.error } : null,
      attempts: [
        {
          messages: s.messages,
          rawText: reply.text,
          rawResponse: reply.raw,
          usage: reply.usage,
          durationMs: reply.durationMs,
          finishReason: reply.finishReason ?? null,
          retryCount: reply.retryCount ?? 0,
          retryAttempts: reply.retryAttempts ?? [],
          errorCode: reply.errorCode ?? (parseError ? 'LLM_PARSE_ERROR' : null),
          error: reply.error ?? parseError,
          reflections: s.reflections,
        },
      ],
      // Stash the reflection budget so the router can read it without extra state.
      messages: s.messages,
      _budget: cfg.maxReflections,
    };
  };

  const reflect = (s) => {
    const reason = s.validation?.message || 'previous reply was unusable';
    const feedback = [
      {
        role: 'assistant',
        content: s.rawText || '(empty)',
      },
      {
        role: 'user',
        content:
          `That plan was rejected: ${reason}\n` +
          'Fix it and reply with a corrected JSON plan only.',
      },
    ];

    return {
      messages: [...s.messages, ...feedback],
      reflections: s.reflections + 1,
    };
  };

  const emitPlan = (s) => ({ plan: s.plan });

  const routeAfterThink = (s) => {
    // Validation of the plan happens in the session, which owns map bounds, so
    // here we only decide whether another reflection attempt is affordable and
    // whether the reply was even parseable.
    if (s.plan) return 'emitPlan';

    const budget = tierConfig(s.tier).maxReflections;
    if (s.reflections >= budget) return 'emitPlan';

    return 'reflect';
  };

  return new StateGraph(LordState)
    .addNode('observe', observe)
    .addNode('think', think)
    .addNode('reflect', reflect)
    .addNode('emitPlan', emitPlan)
    .addEdge(START, 'observe')
    .addEdge('observe', 'think')
    .addConditionalEdges('think', routeAfterThink, {
      reflect: 'reflect',
      emitPlan: 'emitPlan',
    })
    .addEdge('reflect', 'think')
    .addEdge('emitPlan', END)
    .compile();
}
