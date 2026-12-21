/**
 * Task schema shared with the VCMI side.
 *
 * The C++ executor validates the same constraints (see LlmTaskSchema.cpp), but
 * keeping a mirrored validator here means a malformed plan is caught before it
 * ever crosses the process boundary, and the error text can be fed straight back
 * to the model for a replan.
 */
import { z } from 'zod';

export const TASK_TYPES = [
  'explore',
  'explore_and_gather',
  'move_and_hold',
  'capture_mine',
  'build_town',
  'recruit_creature',
  'retreat_to_town',
  'visit_object',
  'recruit_hero',
  'teach_spell',
  'learn_spell',
  'transfer_scroll',
  'defend_town',
  'gather_army',
  'upgrade_creatures',
];

export const STOP_CONDITIONS = [
  'reach_target',
  'move_points_exhausted',
  'spot_strong_enemy',
  'discover_town',
  'blocked_terrain',
];

export const ON_STOP = ['pause_and_report', 'local_fallback', 'retreat_to_town'];

/** Task types that carry map coordinates. */
export const COORDINATE_TASK_TYPES = [
  'explore',
  'move_and_hold',
  'capture_mine',
  'visit_object',
];

/** Task types that act on a town and therefore need townId. */
export const TOWN_TASK_TYPES = ['build_town', 'recruit_creature'];

export const taskSchema = z.object({
  taskId: z.string().min(1),
  heroId: z.number().int(),
  taskType: z.enum(TASK_TYPES),
  targetX: z.number().int().optional(),
  targetY: z.number().int().optional(),
  targetZ: z.number().int().optional(),
  reserveMovement: z.number().int().min(0).optional(),
  stopConditions: z.array(z.enum(STOP_CONDITIONS)).optional(),
  onStop: z.enum(ON_STOP).optional(),
  townId: z.number().int().optional(),
  targetId: z.number().int().optional(),
});

export const planSchema = z.object({
  intent: z.string().optional(),
  tasks: z.array(taskSchema),
});

/**
 * Validates a parsed plan for the given map bounds.
 * Returns a normalized error code plus a message the model can act on.
 */
export function validatePlan(plan, mapSize) {
  const parsed = planSchema.safeParse(plan);
  if (!parsed.success) {
    return {
      ok: false,
      code: 'SCHEMA_INVALID_PLAN',
      message: parsed.error.issues
        .map((i) => `${i.path.join('.')}: ${i.message}`)
        .join('; '),
    };
  }

  const seen = new Set();
  for (const [index, task] of parsed.data.tasks.entries()) {
    if (seen.has(task.taskId)) {
      return {
        ok: false,
        code: 'SCHEMA_DUPLICATE_TASK_ID',
        message: `task[${index}]: duplicate taskId '${task.taskId}'`,
      };
    }
    seen.add(task.taskId);

    if (COORDINATE_TASK_TYPES.includes(task.taskType)) {
      if (task.targetX === undefined || task.targetY === undefined) {
        return {
          ok: false,
          code: 'SCHEMA_MISSING_COORDINATES',
          message: `task '${task.taskId}': taskType '${task.taskType}' requires targetX and targetY`,
        };
      }
      if (
        task.targetX < 0 ||
        task.targetX >= mapSize.width ||
        task.targetY < 0 ||
        task.targetY >= mapSize.height
      ) {
        return {
          ok: false,
          code: 'SCHEMA_COORDINATE_OUT_OF_BOUNDS',
          message: `task '${task.taskId}': target (${task.targetX}, ${task.targetY}) is outside ${mapSize.width}x${mapSize.height}`,
        };
      }
    }

    if (TOWN_TASK_TYPES.includes(task.taskType) && task.townId === undefined) {
      return {
        ok: false,
        code: 'SCHEMA_MISSING_TOWN',
        message: `task '${task.taskId}': taskType '${task.taskType}' requires townId`,
      };
    }

    if (TOWN_TASK_TYPES.includes(task.taskType) && task.targetId === undefined) {
      return {
        ok: false,
        code: 'SCHEMA_MISSING_TARGET',
        message: `task '${task.taskId}': taskType '${task.taskType}' requires targetId (${task.taskType === 'build_town' ? 'building id' : 'creature id'})`,
      };
    }
  }

  return { ok: true, plan: parsed.data };
}
