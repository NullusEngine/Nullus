import { execFileSync } from 'node:child_process';
import { chmodSync, lstatSync, readdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { ControlFailure } from './errors.js';
import { prepareStateDirectory } from './state-directory.js';

/** Fixed OS ACL helper, not an arbitrary-command execution facility. */
export function privatePermissions(path: string, mode: 'Protect' | 'Check', contents=false): void {
  try {
    const info = lstatSync(path);
    if (info.isSymbolicLink() || (!info.isFile() && !info.isDirectory())) throw new Error('unsafe file');
    if (process.platform === 'win32') {
      const root = process.env.SystemRoot;
      if (!root || !/^[A-Za-z]:\\Windows$/i.test(root)) throw new Error('Windows installation path unavailable');
      const output = execFileSync(join(root, 'System32/WindowsPowerShell/v1.0/powershell.exe'), ['-NoLogo','-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',fileURLToPath(new URL('../../scripts/state-permissions.ps1', import.meta.url)),'-Mode',mode,'-Path',path,...(contents?['-Contents']:[])], { windowsHide:true,timeout:10000,stdio:['ignore','pipe','pipe'] }).toString();
      if (output !== 'OK') throw new Error('ACL verification failed');
    } else {
      if (mode === 'Protect') chmodSync(path, info.isDirectory() ? 0o700 : 0o600);
      const checked = statSync(path);
      if (checked.uid !== process.getuid?.() || (checked.mode & 0o077) !== 0) throw new Error('unsafe permissions');
    }
  } catch { throw new ControlFailure('StatePermissionsUnsafe', 'Private state owner/permissions verification failed.'); }
}
export function protectPrivateDirectory(directory: string): string {
  const root = prepareStateDirectory(directory);
  if(process.platform==='win32'){privatePermissions(root,'Protect',true);return root;}
  privatePermissions(root, 'Protect');
  for (const name of readdirSync(root)) {
    const path = join(root,name);
    if (!lstatSync(path).isFile() || lstatSync(path).isSymbolicLink()) throw new ControlFailure('StatePermissionsUnsafe','Private state must contain regular files only.');
    privatePermissions(path,'Protect');
  }
  return root;
}
export function checkPrivateDirectory(directory: string): string {
  const root = prepareStateDirectory(directory);
  if(process.platform==='win32'){privatePermissions(root,'Check',true);return root;}
  privatePermissions(root,'Check');
  for (const name of readdirSync(root)) {
    const path=join(root,name),info=lstatSync(path);
    if(!info.isFile()||info.isSymbolicLink())throw new ControlFailure('StatePermissionsUnsafe','Private state must contain regular files only.');
    privatePermissions(path,'Check');
  }
  return root;
}
export function readPrivateJson(path: string): unknown {
  privatePermissions(path,'Check');
  if (statSync(path).size > 16384) throw new ControlFailure('InvalidSchema','Credential file exceeds size limit.');
  return JSON.parse(readFileSync(path,'utf8'));
}
export function writePrivateJson(path: string, value: unknown): void {
  writeFileSync(path, JSON.stringify(value)+'\n', { flag:'wx', mode:0o600 });
  privatePermissions(path,'Protect');
}
