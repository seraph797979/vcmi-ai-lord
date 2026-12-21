// Smoke test: verify the local memory plugin works fully offline —
// open a SQLite DB, run migrations, and exercise the vector store.
import { openDb, runMigrations, makeRepos, encodeVector, decodeVector, topKCosine } from '@memtensor/memos-local-plugin';
import { mkdtempSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const home = mkdtempSync(join(tmpdir(), 'memos-smoke-'));
const filepath = join(home, 'memory.db');
console.log('db =', filepath);

const db = openDb({ filepath, agent: 'vcmilord' });
const mig = runMigrations(db);
console.log('migrations applied =', mig.applied.length, '/ total', mig.total);

const repos = makeRepos(db);
console.log('repos =', Object.keys(repos).join(', '));

const a = encodeVector(Float32Array.from([1, 0, 0, 0]));
const b = encodeVector(Float32Array.from([0.9, 0.1, 0, 0]));
const c = encodeVector(Float32Array.from([0, 1, 0, 0]));
console.log('roundtrip =', Array.from(decodeVector(a) ?? []));

// signature: topKCosine(query, rows, k)
const hits = topKCosine(Float32Array.from([1, 0, 0, 0]), [
  { id: 'a', vec: decodeVector(a) },
  { id: 'b', vec: decodeVector(b) },
  { id: 'c', vec: decodeVector(c) },
], 2);
console.log('topKCosine =', JSON.stringify(hits));

db.close();
console.log('db closed');
console.log('SMOKE_OK');
