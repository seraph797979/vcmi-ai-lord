/**
 * Long-term experience memory.
 *
 * Backed by @memtensor/memos-local-plugin, which gives us a local SQLite store
 * with layered memory (L1 traces / L2 policies / L3 world model), reflection
 * scoring and vector retrieval — no external service and no outbound embedding
 * calls, which is exactly what the memory layer needs here.
 *
 * The engine only ever asks for a handful of suggestions per turn; the memory
 * store itself may hold many games' worth of distilled experience.
 */
import { openDb, runMigrations, makeRepos } from '@memtensor/memos-local-plugin';

export class LordMemory {
  constructor({ filepath, agent = 'vcmilord' }) {
    this.filepath = filepath;
    this.agent = agent;
    this.db = null;
    this.repos = null;
    this.enabled = false;
  }

  /** Opens the SQLite store. Returns false when memory is disabled or unusable. */
  open() {
    try {
      this.db = openDb({ filepath: this.filepath, agent: this.agent });
      const migrations = runMigrations(this.db);
      this.repos = makeRepos(this.db);
      this.enabled = true;
      return { ok: true, applied: migrations.applied?.length ?? 0, total: migrations.total ?? 0 };
    } catch (e) {
      this.enabled = false;
      return { ok: false, error: e.message };
    }
  }

  close() {
    try {
      this.db?.close();
    } catch {
      // closing a already-closed db is not an error worth surfacing
    }
    this.db = null;
    this.repos = null;
    this.enabled = false;
  }

  /**
   * Stores one distilled experience record.
   *
   * We deliberately do not store raw interaction logs here: only the structured
   * conclusion (what was learned), tagged so retrieval can filter it. That keeps
   * the store small and avoids leaking entire prompts into long-lived memory.
   */
  async remember({ tags, summary, outcome, weight }) {
    if (!this.enabled || !this.repos) return { ok: false, error: 'memory disabled' };

    try {
      const row = {
        id: `exp-${Date.now()}-${Math.random().toString(36).slice(2, 8)}`,
        ts: Date.now(),
        tags: Array.isArray(tags) ? tags : [],
        summary: String(summary ?? ''),
        outcome: String(outcome ?? 'unknown'),
        weight: Number.isFinite(weight) ? weight : 0,
      };

      const kv = this.repos.kv;
      if (!kv?.set) {
        return { ok: false, error: 'kv repo unavailable' };
      }

      kv.set(`experience:${row.id}`, row);
      return { ok: true, id: row.id };
    } catch (e) {
      return { ok: false, error: e.message };
    }
  }

  /**
   * Recalls experiences matching any of `tags`, newest and highest weight first.
   * Returns an empty list when memory is off so callers need no special casing.
   */
  async recall({ tags = [], limit = 5 } = {}) {
    if (!this.enabled || !this.repos) return [];

    try {
      const kv = this.repos.kv;
      if (!kv?.all) return [];

      const parsed = [];
      for (const item of kv.all() ?? []) {
        if (typeof item?.key !== 'string' || !item.key.startsWith('experience:')) continue;
        // kv stores the row already deserialized
        const row = item.value;
        if (row && typeof row === 'object') parsed.push(row);
      }

      const wanted = new Set(tags);
      return parsed
        .map((row) => {
          let rowTags = [];
          try {
            rowTags = Array.isArray(row.tags) ? row.tags : JSON.parse(row.tags ?? '[]');
          } catch {
            rowTags = [];
          }
          const tagHits = rowTags.filter((t) => wanted.has(t)).length;
          return { row, tagHits };
        })
        .filter((x) => (wanted.size === 0 ? true : x.tagHits > 0))
        .sort((a, b) => b.tagHits - a.tagHits || (b.row.weight ?? 0) - (a.row.weight ?? 0))
        .slice(0, limit)
        .map((x) => x.row);
    } catch {
      return [];
    }
  }
}
