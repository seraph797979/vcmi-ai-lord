/**
 * Multi-bot council meetings.
 *
 * Each participant is a separate CouncilBot with its own LLM message history.
 * The coordinator never asks one model to role-play the whole meeting; it only
 * forwards submissions/objections and asks a chair bot to produce the draft,
 * revisions and final summary.
 *
 * Meeting shape:
 *   1. every participant submits its information and initial suggestion;
 *   2. the chair produces a total proposal;
 *   3. up to three objection rounds: every bot may object (its own counter,
 *      max 3); the chair revises the total proposal after each round;
 *   4. the chair produces the final summary / final plan.
 *
 * Council-internal calls are intentionally not counted against the normal
 * two-call-per-turn plan budget.
 */
import { trimStateToBudget, tierConfig } from './llm.mjs';
import { buildLordSystemPrompt } from './lord-graph.mjs';

export const MAX_OBJECTIONS = 3;
export const MAX_ROUNDS = 3;

export class CouncilError extends Error {
  constructor(message) {
    super(message);
    this.name = 'CouncilError';
  }
}

function parseJsonText(text) {
  if (typeof text !== 'string' || !text.trim()) return null;
  try {
    return JSON.parse(text);
  } catch {
    const match = text.match(/```(?:json)?\s*([\s\S]*?)```/i);
    if (!match) return null;
    try {
      return JSON.parse(match[1]);
    } catch {
      return null;
    }
  }
}

function stateText(state, contextLimit, tier) {
  const trimmed = trimStateToBudget(state, Math.max(2000, contextLimit - 2000), tier);
  return JSON.stringify(trimmed);
}

function dayText(round, bot) {
  return `This is objection round ${round} of ${MAX_ROUNDS}. ${bot.id} has raised ${bot.objectionCount} objection(s) so far and may raise at most ${MAX_OBJECTIONS}. If it objects now, that is objection #${bot.objectionCount + 1}.`;
}

function recentHistory(history) {
  return history.slice(-8).join('\n');
}

function makeParticipantSystem(roleLine) {
  return [
    buildLordSystemPrompt(roleLine),
    '',
    'Council-meeting rule: during a council, follow the exact JSON shape requested in the current message.',
    'The plan shape above is for proposals/final plans; objecting or submitting information may use the shape requested by that message.',
  ].join('\n');
}

class CouncilBot {
  constructor({ id, player, llm, logger, turn, day, tier, system }) {
    this.id = id;
    this.player = player;
    this.llm = llm;
    this.logger = logger;
    this.turn = turn;
    this.day = day;
    this.tier = tier;
    this.thinkingMode = this.llm?.config?.thinkingMode ?? null;
    this.reasoningEffort = this.llm?.config?.reasoningEffort ?? null;
    this.objectionCount = 0;
    this.messages = [{ role: 'system', content: system }];
  }

  async ask(userContent, { reason, jsonMode = true } = {}) {
    const requestMessages = [...this.messages, { role: 'user', content: userContent }];
    const reply = await this.llm.complete(requestMessages, {
      jsonMode,
      thinkingMode: this.thinkingMode,
      reasoningEffort: this.reasoningEffort,
    });

    let parsed = null;
    let error = reply.error ?? null;
    if (!error && jsonMode) {
      parsed = parseJsonText(reply.text);
      if (parsed === null)
        error = 'model returned non-JSON';
    }

    await this.logger?.logCall({
      turn: this.turn,
      day: this.day,
      reason,
      actor: this.id,
      level: this.tier,
      model: this.llm?.config?.model ?? null,
      reasoningEffort: this.reasoningEffort,
      thinkingMode: this.thinkingMode,
      finishReason: reply.finishReason ?? null,
      retryCount: reply.retryCount ?? 0,
      retryAttempts: reply.retryAttempts ?? [],
      durationMs: reply.durationMs ?? null,
      usage: reply.usage ?? null,
      success: !error,
      error,
      validation: error ? { ok: false, code: 'COUNCIL_REPLY_INVALID', message: error } : { ok: true, code: null, message: null },
      request: JSON.stringify(requestMessages),
      rawResponse: reply.raw ?? reply.text ?? null,
      parsed,
    });

    if (error)
      throw new CouncilError(`${this.id} (${reason ?? 'council'}): ${error}`);

    this.messages.push({ role: 'user', content: userContent });
    this.messages.push({ role: 'assistant', content: reply.text ?? '' });
    this.logger?.event?.('info', 'council bot action', {
      actor: this.id,
      player: this.player,
      reason,
      turn: this.turn,
      day: this.day,
      objectionCount: this.objectionCount,
      parsed,
    });
    return { parsed, reply };
  }
}

function allianceParticipants(state) {
  const self = String(state.player ?? '');
  const byPlayer = new Map();
  if (self)
    byPlayer.set(self, { player: self, state });

  for (const ally of Array.isArray(state.allies) ? state.allies : []) {
    const player = String(ally?.player ?? '');
    if (!player || player === self)
      continue;
    byPlayer.set(player, {
      player,
      state: {
        player,
        resources: ally.resources ?? {},
        heroes: ally.heroes ?? [],
        towns: ally.towns ?? [],
        turn: state.turn,
        day: state.day,
        week: state.week,
        dayOfWeek: state.dayOfWeek,
      },
    });
  }
  return [...byPlayer.values()].sort((a, b) => a.player.localeCompare(b.player));
}

function allianceKey(participants, turn) {
  return `${turn}:${participants.map((p) => p.player).sort().join(',')}`;
}

function requireGuidance(parsed, players) {
  if (!parsed || typeof parsed !== 'object' || typeof parsed.guidance !== 'object' || parsed.guidance === null)
    throw new CouncilError('alliance council response has no guidance object');

  const guidance = {};
  for (const player of players) {
    const value = parsed.guidance[player];
    if (typeof value !== 'string' || !value.trim())
      throw new CouncilError(`alliance council response has no guidance for '${player}'`);
    guidance[player] = value.trim();
  }
  return {
    summary: typeof parsed.summary === 'string' ? parsed.summary : '',
    guidance,
  };
}

function proposalShapeText(kind, players) {
  if (kind === 'plan')
    return 'Reply with JSON {"intent":"<one sentence>","tasks":[...]} using the normal task schema.';
  return `Reply with JSON {"summary":"<meeting summary>","guidance":{${players.map((p) => `"${p}":"<guidance for ${p}>"`).join(',')}}}.`;
}

async function runObjectionRounds({ bots, chair, proposal, kind, players, history, validateProposal }) {
  for (let round = 1; round <= MAX_ROUNDS; ++round) {
    const objections = [];
    for (const bot of bots) {
      if (bot.objectionCount >= MAX_OBJECTIONS)
        continue;

      const user = [
        dayText(round, bot),
        '',
        `Current total proposal:\n${JSON.stringify(proposal)}`,
        '',
        recentHistory(history),
        '',
        'If you have no objection, reply exactly {"objection": false}.',
        'If you object, reply {"objection": true, "text": "<your objection and suggested change>"}.',
      ].join('\n');
      const { parsed } = await bot.ask(user, { reason: `council_objection_${round}` });
      if (!parsed || typeof parsed !== 'object')
        throw new CouncilError(`${bot.id}: objection response must be a JSON object`);
      if (parsed.objection === true) {
        const text = typeof parsed.text === 'string' ? parsed.text.trim() : '';
        if (!text)
          throw new CouncilError(`${bot.id}: objection true but no text`);
        bot.objectionCount += 1;
        objections.push({ bot: bot.id, player: bot.player, round, objectionNumber: bot.objectionCount, text });
        history.push(`${bot.id} objection #${bot.objectionCount} (round ${round}): ${text}`);
      } else if (parsed.objection !== false) {
        throw new CouncilError(`${bot.id}: objection response must contain boolean 'objection'`);
      }
    }

    chair.logger?.event?.('info', `council objection round ${round} result`, {
      participants: bots.length,
      objections: objections.map((o) => ({ bot: o.bot, player: o.player, objectionNumber: o.objectionNumber, text: o.text })),
    });

    if (objections.length === 0)
      return { proposal, history, stopped: 'no-objection' };

    const objectionText = objections
      .map((o) => `- ${o.bot} (${o.player}) objection #${o.objectionNumber}: ${o.text}`)
      .join('\n');
    const chairUser = [
      `Objection round ${round} ended with these objections:`,
      objectionText,
      '',
      `Current total proposal:\n${JSON.stringify(proposal)}`,
      '',
      'Revise the total proposal to address these objections.',
      proposalShapeText(kind, players),
    ].join('\n');
    const { parsed: revised } = await chair.ask(chairUser, { reason: `council_chair_revision_${round}` });
    proposal = validateProposal(revised);
    history.push(`Chair revision after round ${round}: ${JSON.stringify(proposal)}`);
    chair.logger?.event?.('info', `council chair revision ${round} ready`, {
      participants: bots.length,
      objections: objections.length,
      proposal,
    });
  }

  chair.logger?.event?.('info', 'council objection rounds finished', {
    participants: bots.length,
    stopped: 'max-rounds',
  });
  return { proposal, history, stopped: 'max-rounds' };
}

export async function runLordCouncilMeeting({ session, state, tier, allianceGuidance }) {
  const contextLimit = session.contextLimit ?? 20000;
  const heroes = Array.isArray(state.heroes) ? state.heroes : [];
  if (heroes.length === 0)
    return null;

  const turn = Number(state.turn ?? session.turn ?? 0);
  const day = Number(state.day ?? turn);
  const stateBlob = stateText(state, contextLimit, tier);
  const history = [];
  const bots = [];
  session.logger?.event?.('info', 'Lord council start', {
    player: session.player,
    turn,
    day,
    heroes: heroes.length,
    allianceGuidance: Boolean(allianceGuidance),
  });

  for (const hero of heroes) {
    const system = makeParticipantSystem(
      `You are the hero bot for hero id=${hero.id}${hero.name ? ` (${hero.name})` : ''} in a Lord council. You speak only for this hero.`
    );
    const bot = new CouncilBot({
      id: `hero:${hero.id}`,
      player: String(state.player ?? session.player),
      llm: session.llm,
      logger: session.logger,
      turn,
      day,
      tier,
      system,
    });
    bots.push(bot);

    const user = [
      `Hero bot ${hero.id}: submit your information and initial suggestion for this turn.`,
      'Only propose tasks whose heroId is this hero.',
      allianceGuidance ? `Alliance council guidance to respect:\n${allianceGuidance}` : '',
      `Current faction state:\n${stateBlob}`,
      'Reply with JSON {"intent":"<one sentence>","tasks":[...]} using the normal task schema.',
    ].filter(Boolean).join('\n');
    const { parsed } = await bot.ask(user, { reason: 'lord_council_initial' });
    history.push(`${bot.id} initial submission: ${JSON.stringify(parsed)}`);
  }

  const chair = new CouncilBot({
    id: 'lord:chair',
    player: String(state.player ?? session.player),
    llm: session.llm,
    logger: session.logger,
    turn,
    day,
    tier,
    system: buildLordSystemPrompt(
      'You are the lord chair of a Lord council: you arbitrate the hero bots and produce the final plan for your faction.'
    ),
  });

  const chairUser = [
    'Hero bots submitted their information and initial suggestions:',
    ...history,
    '',
    'Alliance council guidance to respect:',
    allianceGuidance ?? '(none — this is a faction-only Lord council)',
    '',
    `Current faction state:\n${stateBlob}`,
    '',
    'Generate the total proposal for discussion.',
    'Reply with JSON {"intent":"<one sentence>","tasks":[...]} using the normal task schema.',
  ].join('\n');
  const { parsed: totalProposal } = await chair.ask(chairUser, { reason: 'lord_council_total' });
  if (!totalProposal || typeof totalProposal !== 'object')
    throw new CouncilError('lord council total proposal is not an object');
  history.push(`Lord chair total proposal: ${JSON.stringify(totalProposal)}`);
  session.logger?.event?.('info', 'Lord council total proposal ready', {
    player: session.player,
    turn,
    tasks: Array.isArray(totalProposal.tasks) ? totalProposal.tasks.length : null,
  });

  const validated = await runObjectionRounds({
    bots,
    chair,
    proposal: totalProposal,
    kind: 'plan',
    players: [String(state.player ?? session.player)],
    history,
    validateProposal: (value) => {
      if (!value || typeof value !== 'object' || !Array.isArray(value.tasks))
        throw new CouncilError('lord council proposal must contain a tasks array');
      return value;
    },
  });

  const finalChair = [
    'The objection rounds are finished.',
    `Current final proposal:\n${JSON.stringify(validated.proposal)}`,
    '',
    'As lord chair, issue the final plan for this turn. Use the full faction state and the council discussion.',
    'Reply with JSON {"intent":"<one sentence>","tasks":[...]} using the normal task schema.',
  ].join('\n');
  const { parsed: finalPlan } = await chair.ask(finalChair, { reason: 'lord_council_final' });
  if (!finalPlan || typeof finalPlan !== 'object' || !Array.isArray(finalPlan.tasks))
    throw new CouncilError('lord council final plan must contain a tasks array');
  session.logger?.event?.('info', 'Lord council final plan ready', {
    player: session.player,
    turn,
    intent: finalPlan.intent ?? null,
    tasks: finalPlan.tasks.length,
    stopped: validated.stopped,
  });

  const context = [
    allianceGuidance ? `Alliance council guidance for this faction:\n${allianceGuidance}` : null,
    'Lord council final plan:',
    JSON.stringify(finalPlan),
    `Lord council discussion:\n${history.join('\n')}`,
  ].filter(Boolean).join('\n\n');

  return { plan: finalPlan, context };
}

export class CouncilCoordinator {
  constructor({ getSession }) {
    this.getSession = getSession;
    this.guidanceByKey = new Map();
    this.reconveneUsed = new Set();
  }

  participants(state) {
    return allianceParticipants(state);
  }

  lookupGuidance(state) {
    const player = String(state.player ?? '');
    if (!player)
      return null;
    const participants = this.participants(state);
    if (participants.length < 2)
      return null;
    const key = allianceKey(participants, Number(state.turn ?? 0));
    const cached = this.guidanceByKey.get(key);
    if (!cached)
      return null;
    if (!cached.guidance?.[player])
      throw new CouncilError(`alliance council cache has no guidance for '${player}'`);
    return cached;
  }

  async ensureAllianceGuidance({ session, state, tier, reconvene = false }) {
    const participants = this.participants(state);
    const players = participants.map((p) => p.player);
    const player = String(state.player ?? session.player);
    if (participants.length < 2)
      throw new CouncilError(`alliance council requires at least two allied AI lords; found [${players.join(', ')}]`);

    const turn = Number(state.turn ?? session.turn ?? 0);
    const key = allianceKey(participants, turn);
    const cached = this.guidanceByKey.get(key);

    if (!reconvene && cached) {
      if (!cached.guidance?.[player])
        throw new CouncilError(`alliance council cache has no guidance for '${player}'`);
      session.logger?.event?.('info', 'Alliance council cache hit', { player, key });
      return cached;
    }

    if (reconvene) {
      if (this.reconveneUsed.has(key)) {
        session.logger?.event?.('warn', 'Alliance council reconvene already used today; reusing cached guidance', { player, key });
        if (cached)
          return cached;
        throw new CouncilError('alliance council reconvene already used and no cached guidance exists');
      }
    }

    session.logger?.event?.('info', reconvene ? 'Alliance council reconvene triggered' : 'Alliance council triggered', {
      player,
      key,
      participants: players,
    });
    const meeting = await this.runAllianceMeeting({ session, state, tier, participants, players });
    this.guidanceByKey.set(key, meeting);
    if (reconvene)
      this.reconveneUsed.add(key);
    return meeting;
  }

  async runAllianceMeeting({ session, state, tier, participants, players }) {
    const contextLimit = session.contextLimit ?? 20000;
    const turn = Number(state.turn ?? session.turn ?? 0);
    const day = Number(state.day ?? turn);
    const chairPlayer = String(state.player ?? session.player);
    const history = [];
    const bots = [];
    const stateTexts = {};
    session.logger?.event?.('info', 'Alliance council start', {
      chair: chairPlayer,
      participants: players,
      turn,
      day,
    });

    for (const participant of participants) {
      const participantSession = participant.player === session.player
        ? session
        : this.getSession(participant.player);
      if (!participantSession || !participantSession.llm)
        throw new CouncilError(`no session available for allied lord '${participant.player}'`);

      const system = makeParticipantSystem(
        `You are the lord bot for faction '${participant.player}' attending an alliance council. You speak only for your own faction.`
      );
      const bot = new CouncilBot({
        id: `lord:${participant.player}`,
        player: participant.player,
        llm: participantSession.llm,
        logger: participantSession.logger,
        turn,
        day,
        tier,
        system,
      });
      bots.push(bot);

      const ownState = stateText(participant.state, participantSession.contextLimit ?? contextLimit, tier);
      stateTexts[participant.player] = ownState;
      const user = [
        `Lord bot '${participant.player}': submit your information and initial suggestion for this alliance council.`,
        `Your faction state:\n${ownState}`,
        'Reply with JSON {"intent":"<one sentence>","tasks":[...]} for your own faction.',
      ].join('\n');
      const { parsed } = await bot.ask(user, { reason: 'alliance_council_initial' });
      history.push(`${participant.player} initial submission: ${JSON.stringify(parsed)}`);
    }

    const chair = bots.find((bot) => bot.player === chairPlayer);
    if (!chair)
      throw new CouncilError(`alliance council chair '${chairPlayer}' is not among participants`);

    const allStateText = participants
      .map((p) => `### ${p.player}\n${stateTexts[p.player]}`)
      .join('\n\n');
    const chairUser = [
      'Allied lord bots submitted their information and initial suggestions:',
      ...history,
      '',
      'All faction states:',
      allStateText,
      '',
      'Generate the total proposal for the alliance to discuss.',
      proposalShapeText('guidance', players),
    ].join('\n');
    const { parsed: totalProposal } = await chair.ask(chairUser, { reason: 'alliance_council_total' });
    const validatedTotal = requireGuidance(totalProposal, players);
    history.push(`Alliance chair total proposal: ${JSON.stringify(validatedTotal)}`);
    session.logger?.event?.('info', 'Alliance council total proposal ready', {
      chair: chairPlayer,
      participants: players,
      summary: validatedTotal.summary,
    });

    const validated = await runObjectionRounds({
      bots,
      chair,
      proposal: validatedTotal,
      kind: 'guidance',
      players,
      history,
      validateProposal: (value) => requireGuidance(value, players),
    });

    const chairFinal = [
      'The objection rounds are finished.',
      `Current final draft:\n${JSON.stringify(validated.proposal)}`,
      '',
      'Provide the final meeting summary and per-lord guidance for every participating lord.',
      proposalShapeText('guidance', players),
    ].join('\n');
    const { parsed: finalReply } = await chair.ask(chairFinal, { reason: 'alliance_council_final' });
    const final = requireGuidance(finalReply, players);
    session.logger?.event?.('info', 'Alliance council final guidance ready', {
      chair: chairPlayer,
      participants: players,
      summary: final.summary,
      guidance: final.guidance,
    });

    return {
      summary: final.summary,
      guidance: final.guidance,
      participants: players,
      turn,
    };
  }
}
