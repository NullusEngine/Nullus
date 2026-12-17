import { lstatSync, mkdirSync, realpathSync } from 'node:fs';
import { parse, resolve, relative, join } from 'node:path';
import { ControlFailure } from './errors.js';

export function prepareStateDirectory(directory: string): string {
  const absolute = resolve(directory);
  const root = parse(absolute).root;
  if (absolute === root) throw new ControlFailure('PermissionDenied', 'A dedicated state directory is required.');
  const parts = relative(root, absolute).split(/[\\/]/);
  if (parts.some(part => ['assets', '.git', '.aws', '.codex', '.agents'].includes(part.toLowerCase())))
    throw new ControlFailure('PermissionDenied', 'State cannot be placed inside asset, repository-management or credential directories.');
  let current = root;
  for (const part of parts) {
    current = join(current, part);
    let stat;
    try { stat = lstatSync(current); }
    catch (error) { if ((error as NodeJS.ErrnoException).code !== 'ENOENT') throw error; mkdirSync(current, { mode: 0o700 }); stat = lstatSync(current); }
    if (!stat.isDirectory() || stat.isSymbolicLink()) throw new ControlFailure('PermissionDenied', 'State directory must not traverse links or non-directories.');
  }
  for (const name of ['operations.sqlite', 'operations.sqlite-wal', 'operations.sqlite-shm']) {
    try { const stat = lstatSync(join(absolute, name)); if (!stat.isFile() || stat.isSymbolicLink()) throw new ControlFailure('PermissionDenied', 'State files must be regular files.'); }
    catch (error) { if ((error as NodeJS.ErrnoException).code !== 'ENOENT') throw error; }
  }
  return realpathSync(absolute);
}
