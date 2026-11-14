// Prints the newest release tag among the arguments (v0.1-alpha < v0.2-rc1 < v0.2 < v0.2.1), or nothing.
// The docs workflow uses it to name the release on the Downloads page:
//   node scripts/latest-release.mjs $(git tag --list 'v[0-9]*')
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseTag, compareTags } from './prepare.mjs';

export function latest(tags) {
  let best = null;
  for (const t of tags) {
    const p = parseTag(t);
    if (p && (!best || compareTags(p, best.p) > 0)) best = { t: t.trim(), p };
  }
  return best ? best.t : null;
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const t = latest(process.argv.slice(2));
  if (t) console.log(t);
}
