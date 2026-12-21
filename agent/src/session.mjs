/**
 * Per-player lord session: owns the turn budget, the reasoning graph and the
 * memory connection for exactly one bot.
 *
 * Isolation (requirements §9): one session per player, no shared planning
 * context. The only cross-player path is the explicitly enabled alliance
 * council, which coordinates the allied lord bots in council.mjs; ordinary
 * planning never reads another player's state.
 *
 * Budget (requirements §4.1): a hard cap on LLM round-trips per bot per turn.
 * When the cap is hit we stop calling the model and let the executor work with
 * what it already has, rather than stalling the game.
 */

import { runLordCouncilMeeting } from './council.mjs';
import { tierConfig } from './llm.mjs';

function isDaySelected(mask, dayOfWeek) {
  const day = Number(dayOfWeek);
  const bits = Number(mask) || 0;
  return Number.isInteger(day) && day >= 1 && day <= 7 && (bits & (1 << (day - 1))) !== 0;
}

export class LordSession {
  constructor({ player, graph, llm, logger, memory, councilCoordinator = null, maxCallsPerTurn = 8, contextLimit = 20000 }) {
    this.player = player;
    this.graph = graph;
    this.llm = llm;
    this.logger = logger;
    this.memory = memory;
    this.councilCoordinator = councilCoordinator;
    this.lordCouncilTurn = null;
    this.lordCouncilReconveneTurn = null;
    this.lordCouncilContext = null;
    this.tier = 1;
    this.maxCallsPerTurn = Math.max(1, Math.min(64, Number(maxCallsPerTurn) || 8));
    this.contextLimit = Math.max(2000, Number(contextLimit) || 20000);

    this.turn = null;
    this.gameId = null;
    this.callsThisTurn = 0;
    this.turns = [];
    this.lastIntent = '';
  }

  /** Called by the executor at the start of each of this player's turns. */
  beginTurn({ turn, day, state, tier, planningAttempt = null }) {
    const gameId = state?.gameId ?? null;
    // planningAttempt === 1 starts a fresh C++ planning session. This also
    // happens after loading a save at the same turn, where turn/gameId may
    // not change but the old session's call count must not be reused.
    const newPlanningSession = planningAttempt === 1;
    if (newPlanningSession || this.turn !== turn || (gameId !== null && this.gameId !== null && gameId !== this.gameId)) {
      this.turn = turn;
      this.gameId = gameId;
      this.callsThisTurn = 0;
      this.turns = [];
      this.lastIntent = '';
    } else if (this.gameId === null) {
      this.gameId = gameId;
    }
    this.tier = tier;
    this.pending = { turn, day, state, tier };
  }

  get budgetLeft() {
    return Math.max(0, this.maxCallsPerTurn - this.callsThisTurn);
  }

  /**
   * Runs the faction/alliance council meetings needed for this request and
   * returns the text handed to the final lord plan. Council-internal LLM calls
   * are deliberately not counted in callsThisTurn.
   */
  async buildCouncilContext({ state, tier, reason, council, councilReconvene }) {
    const cfg = council ?? {};
    const dayOfWeek = state.dayOfWeek ?? 1;
    const turn = Number(state.turn ?? this.turn ?? 0);
    const normalPlan = reason === 'plan_turn';
    const allianceEnabled = Boolean(cfg.allianceMode && cfg.lordCouncil);
    const lordEnabled = Boolean(cfg.mode);
    const parts = [];
    this.logger?.event?.('info', 'council scheduling check', {
      player: this.player,
      reason,
      turn,
      dayOfWeek,
      mode: Boolean(cfg.mode),
      allianceMode: Boolean(cfg.allianceMode),
      lordCouncil: Boolean(cfg.lordCouncil),
      modeDays: cfg.modeDays ?? null,
      lordCouncilDays: cfg.lordCouncilDays ?? null,
      councilReconvene: Boolean(councilReconvene),
    });

    if (allianceEnabled && !this.councilCoordinator)
      throw new Error('alliance council requested but no council coordinator is configured');

    let allianceGuidance = null;
    if (allianceEnabled) {
      const normalDue = normalPlan && isDaySelected(cfg.lordCouncilDays, dayOfWeek);
      if (councilReconvene || normalDue) {
        const meeting = await this.councilCoordinator.ensureAllianceGuidance({
          session: this,
          state,
          tier,
          reconvene: Boolean(councilReconvene),
        });
        allianceGuidance = meeting.guidance[this.player] ?? null;
      } else {
        const cached = this.councilCoordinator.lookupGuidance(state);
        if (cached)
          allianceGuidance = cached.guidance[this.player] ?? null;
      }
    }
    if (allianceGuidance) {
      this.logger?.event?.('info', 'alliance council guidance applied', { player: this.player, turn });
      parts.push(`Alliance council guidance for your faction:\n${allianceGuidance}`);
    }

    let lordContext = null;
    let finalPlan = null;
    if (lordEnabled) {
      if (councilReconvene) {
        if (this.lordCouncilReconveneTurn !== turn) {
          this.lordCouncilReconveneTurn = turn;
          this.lordCouncilTurn = turn;
          const meeting = await runLordCouncilMeeting({ session: this, state, tier, allianceGuidance });
          lordContext = meeting?.context ?? null;
          finalPlan = meeting?.plan ?? null;
        } else if (this.lordCouncilContext?.turn === turn) {
          lordContext = this.lordCouncilContext.text;
        }
      } else if (normalPlan && isDaySelected(cfg.modeDays, dayOfWeek) && this.lordCouncilTurn !== turn) {
        this.lordCouncilTurn = turn;
        const meeting = await runLordCouncilMeeting({ session: this, state, tier, allianceGuidance });
        lordContext = meeting?.context ?? null;
        finalPlan = meeting?.plan ?? null;
      } else if (this.lordCouncilContext?.turn === turn) {
        lordContext = this.lordCouncilContext.text;
      }
    }
    if (lordContext) {
      this.lordCouncilContext = { turn, text: lordContext };
      parts.push(lordContext);
      this.logger?.event?.('info', 'lord council context applied', {
        player: this.player,
        turn,
        hasFinalPlan: Boolean(finalPlan),
      });
    }

    return { context: parts.length ? parts.join('\n\n') : null, finalPlan };
  }

  /**
   * Plans the turn. Returns the exact object the MCP tool will return.
   * On any failure the returned plan is empty and `error` explains why; the
   * executor must stop this turn instead of silently falling back to native AI.
   */
  async planTurn({ reason = 'plan_turn', stopReason = null, stoppedTaskId = null, tier = 1, importantReport = false, council = null, councilReconvene = false } = {}) {
    const budgetExhausted = this.callsThisTurn >= this.maxCallsPerTurn;
    if (!importantReport && budgetExhausted) {
      await this.logger.logCall({
        turn: this.turn,
        day: this.pending?.day,
        reason,
        level: tier,
        success: false,
        error: 'per-turn call budget exhausted',
        validation: { ok: false, code: 'BUDGET_EXHAUSTED', message: 'per-turn call budget exhausted' },
        request: null,
        rawResponse: null,
      });
      return { intent: '', tasks: [], error: 'budget exhausted', errorCode: 'BUDGET_EXHAUSTED', validationRejected: false };
    }

    const state = this.pending?.state ?? {};
    this.logger?.event?.('info', 'planTurn start', {
      player: this.player,
      reason,
      turn: state.turn ?? this.turn,
      day: state.day,
      tier,
      callsThisTurn: this.callsThisTurn,
      maxCallsPerTurn: this.maxCallsPerTurn,
      importantReport,
      importantReportExempt: importantReport && budgetExhausted,
      councilReconvene: Boolean(councilReconvene),
    });
    const importantReportExempt = importantReport && budgetExhausted;
    const planAttempt = importantReportExempt ? null : this.callsThisTurn + 1;
    const maxCallsForTurn = this.maxCallsPerTurn;
    if (!importantReportExempt) this.callsThisTurn += 1;

    let councilContext = null;
    let councilPlan = null;
    try {
      const councilResult = await this.buildCouncilContext({ state, tier, reason, council, councilReconvene });
      councilContext = councilResult.context;
      councilPlan = councilResult.finalPlan;
    } catch (e) {
      this.logger?.event?.('error', 'council failed', { player: this.player, reason, error: e.message });
      await this.logger.logCall({
        turn: this.turn,
        day: state.day,
        reason: 'council_error',
        level: tier,
        success: false,
        error: e.message,
        validation: { ok: false, code: 'COUNCIL_ERROR', message: e.message },
        request: null,
        rawResponse: null,
      });
      return {
        intent: '',
        tasks: [],
        error: `council failed: ${e.message}`,
        errorCode: 'COUNCIL_ERROR',
        validationRejected: false,
        fatal: true,
        stopReasonHandled: stopReason,
        stoppedTaskId,
      };
    }

    if (councilPlan) {
      this.logger?.event?.('info', 'council final plan received', {
        player: this.player,
        reason,
        intent: councilPlan.intent ?? null,
        tasks: Array.isArray(councilPlan.tasks) ? councilPlan.tasks.length : null,
      });
      const validation = this.validate(councilPlan, state);
      this.lastIntent = councilPlan.intent ?? '';
      this.turns.push({
        turn: state.turn ?? this.turn,
        intent: this.lastIntent,
        taskCount: validation.ok ? validation.plan.tasks.length : 0,
        note: 'lord council final plan',
      });
      if (!validation.ok) {
        return {
          intent: '',
          tasks: [],
          error: validation.message,
          errorCode: validation.code,
          // Any unusable plan is fatal. Schema/guard use the validation-specific
          // flag; output/parse failures use fatal.
          validationRejected: /^(SCHEMA_|GUARD_)/.test(validation.code ?? ''),
          fatal: true,
          stopReasonHandled: stopReason,
          stoppedTaskId,
        };
      }
      return {
        intent: this.lastIntent,
        tasks: validation.plan.tasks,
        mainHeroId: councilPlan.mainHeroId ?? state.mainHeroId ?? -1,
        error: null,
      };
    }

    let result = await this.graph.invoke({
      state,
      turn: state.turn ?? this.turn ?? 0,
      tier,
      contextLimit: this.contextLimit,
      planAttempt,
      maxCallsPerTurn: maxCallsForTurn,
      importantReport,
      importantReportExempt,
      stopReason,
      stoppedTaskId,
      councilContext,
    });

    let lastAttempt = (result.attempts ?? []).at(-1) ?? {};
    let validation = this.validate(result.plan, state);
    if (!validation.ok && /^(SCHEMA_|GUARD_)/.test(validation.code ?? '')) {
      this.logger?.event?.('warn', 'plan validation rejected; performing one correction retry', {
        player: this.player,
        code: validation.code,
        error: validation.message,
      });
      result = await this.graph.invoke({
        state,
        turn: state.turn ?? this.turn ?? 0,
        tier,
        contextLimit: this.contextLimit,
        planAttempt,
        maxCallsPerTurn: maxCallsForTurn,
        importantReport,
        importantReportExempt,
        stopReason,
        stoppedTaskId,
        councilContext,
        validationError: validation.message,
      });
      lastAttempt = (result.attempts ?? []).at(-1) ?? {};
      validation = this.validate(result.plan, state);
    }
    this.logger?.event?.('info', 'graph plan result', {
      player: this.player,
      reason,
      intent: result.plan?.intent ?? null,
      tasks: Array.isArray(result.plan?.tasks) ? result.plan.tasks.length : null,
      validationOk: validation.ok,
      error: lastAttempt.error ?? (validation.ok ? null : validation.message),
    });

    await this.logger.logCall({
      turn: state.turn ?? this.turn,
      day: state.day,
      reason,
      level: tier,
      model: this.llm?.config?.model ?? null,
      reasoningEffort: this.llm?.config?.reasoningEffort ?? null,
      thinkingMode: this.llm?.config?.thinkingMode ?? null,
      finishReason: lastAttempt.finishReason ?? null,
      retryCount: lastAttempt.retryCount ?? 0,
      retryAttempts: lastAttempt.retryAttempts ?? [],
      durationMs: lastAttempt.durationMs ?? null,
      usage: lastAttempt.usage ?? null,
      success: validation.ok,
      error: lastAttempt.error ?? (validation.ok ? null : validation.message),
      validation,
      // Full prompt of the final attempt — the artifact needed to diagnose a bad decision.
      request: JSON.stringify(lastAttempt.messages ?? []),
      // Untouched model output, kept even when parsing failed.
      rawResponse: lastAttempt.rawResponse ?? lastAttempt.rawText ?? null,
      parsed: result.plan ?? null,
    });

    if (!validation.ok) {
      return {
        intent: '',
        tasks: [],
        error: validation.code === 'PLAN_MISSING'
          ? (lastAttempt.error ?? validation.message)
          : validation.message,
        errorCode: validation.code === 'PLAN_MISSING' && lastAttempt.errorCode
          ? lastAttempt.errorCode
          : validation.code,
        // Any unusable plan is fatal. Schema/guard use the validation-specific
        // flag; output/parse failures use fatal.
        validationRejected: /^(SCHEMA_|GUARD_)/.test(validation.code ?? ''),
        fatal: true,
        stopReasonHandled: stopReason,
        stoppedTaskId,
      };
    }

    this.lastIntent = validation.plan.intent ?? '';
    this.turns.push({
      turn: state.turn ?? this.turn,
      intent: this.lastIntent,
      taskCount: validation.plan.tasks.length,
      note: stopReason ? `replan after ${stopReason}` : null,
    });

    return {
      intent: this.lastIntent,
      tasks: validation.plan.tasks,
      mainHeroId: validation.plan.mainHeroId ?? state.mainHeroId ?? -1,
      error: null,
    };
  }

  /** Runs the schema/structure check that owns knowledge of map bounds. */
  validate(plan, state) {
    if (!plan) {
      return { ok: false, code: 'PLAN_MISSING', message: 'model produced no parsable plan' };
    }

    const mapSize = {
      width: state.mapWidth ?? 0,
      height: state.mapHeight ?? 0,
    };

    if (plan.mainHeroId !== undefined && plan.mainHeroId !== null) {
      const heroes = Array.isArray(state.heroes) ? state.heroes : [];
      if (!Number.isInteger(plan.mainHeroId) || !heroes.some((hero) => hero && hero.id === plan.mainHeroId)) {
        return {
          ok: false,
          code: 'SCHEMA_INVALID_MAIN_HERO',
          message: `mainHeroId ${plan.mainHeroId} is not an owned hero id`,
        };
      }
    }

    if (!Array.isArray(plan.tasks)) {
      return { ok: false, code: 'SCHEMA_MISSING_TASKS', message: "'tasks' must be an array" };
    }

    const noCoordinates = new Set([
      'explore_and_gather',
      'build_town', 'recruit_creature', 'recruit_hero', 'teach_spell', 'learn_spell',
      'transfer_scroll', 'defend_town', 'gather_army', 'upgrade_creatures', 'retreat_to_town',
    ]);
    const seen = new Set();
    for (const [i, task] of plan.tasks.entries()) {
      if (!task || typeof task.taskId !== 'string' || task.taskId.length === 0) {
        return { ok: false, code: 'SCHEMA_MISSING_FIELD', message: `task[${i}]: missing taskId` };
      }
      if (seen.has(task.taskId)) {
        return {
          ok: false,
          code: 'SCHEMA_DUPLICATE_TASK_ID',
          message: `duplicate taskId '${task.taskId}'`,
        };
      }
      seen.add(task.taskId);

      const exploreTargetOmitted = task.taskType === 'explore' &&
        task.targetX === undefined && task.targetY === undefined;
      if (!noCoordinates.has(task.taskType) && !exploreTargetOmitted)
      {
        if (!Number.isInteger(task.targetX) || !Number.isInteger(task.targetY)) {
          return {
            ok: false,
            code: 'SCHEMA_MISSING_FIELD',
            message: `task '${task.taskId}': missing numeric targetX/targetY`,
          };
        }
        const targetZ = task.targetZ ?? 0;
        const levels = state.mapLevels ?? 1;
        if (mapSize.width > 0 && mapSize.height > 0 &&
            (task.targetX < 0 || task.targetX >= mapSize.width ||
             task.targetY < 0 || task.targetY >= mapSize.height ||
             targetZ < 0 || targetZ >= levels)) {
          return {
            ok: false,
            code: 'SCHEMA_COORDINATE_OUT_OF_BOUNDS',
            message: `task '${task.taskId}': target (${task.targetX}, ${task.targetY}, ${targetZ}) is outside the map bounds ${mapSize.width}x${mapSize.height}x${levels}`,
          };
        }
      }

      if (task.taskType === 'recruit_hero' && (!Array.isArray(task.choices) || task.choices.length === 0)) {
        return {
          ok: false,
          code: 'SCHEMA_MISSING_CHOICES',
          message: `task '${task.taskId}': recruit_hero requires a non-empty choices array`,
        };
      }
      if (typeof task.heroId !== 'number') {
        // build_town / recruit_creature / recruit_hero are town actions: the model sometimes
        // omits heroId for them even though the executor still requires a task
        // owner for guard/logging. Fill it from an owned hero instead of
        // rejecting an otherwise executable town task.
        const isTownTask = task.taskType === 'build_town' || task.taskType === 'recruit_creature' || task.taskType === 'recruit_hero';
        const ownedHero = isTownTask && Array.isArray(state.heroes)
          ? state.heroes.find((hero) => hero && Number.isInteger(hero.id))
          : null;
        if (ownedHero) {
          task.heroId = ownedHero.id;
          this.logger?.event?.('warn', 'town task missing heroId; assigned owned hero', {
            taskId: task.taskId,
            taskType: task.taskType,
            heroId: ownedHero.id,
          });
          continue;
        }
        return {
          ok: false,
          code: 'SCHEMA_MISSING_FIELD',
          message: `task '${task.taskId}': missing heroId`,
        };
      }
    }

    return { ok: true, plan };
  }

  /** Data the post-game reflection needs about this session. */
  getTrajectory() {
    return this.turns;
  }
}

/** Registry of sessions, one per player, with strict isolation. */
export class SessionManager {
  constructor(factory) {
    this.factory = factory;
    this.sessions = new Map();
  }

  get(player) {
    if (!this.sessions.has(player)) {
      this.sessions.set(player, this.factory(player));
    }
    return this.sessions.get(player);
  }

  has(player) {
    return this.sessions.has(player);
  }

  players() {
    return [...this.sessions.keys()];
  }

  clear() {
    this.sessions.clear();
  }
}
