import { spawnSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
const cwd = fileURLToPath(new URL('../vendor/doc2h5/', import.meta.url));
const pnpm = fileURLToPath(new URL('../node_modules/pnpm/bin/pnpm.cjs', import.meta.url));
for (const args of [
  ['install', '--frozen-lockfile'],
  ['--filter', '@doc2h5/player', 'exec', 'tsup'],
  ['--filter', '@doc2h5/core', 'run', 'build'],
]) {
  const result = spawnSync(process.execPath, [pnpm, ...args], { cwd, stdio: 'inherit' });
  if (result.error) throw result.error;
  if (result.status !== 0) process.exit(result.status ?? 1);
}
