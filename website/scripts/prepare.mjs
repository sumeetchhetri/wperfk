// Runs before every start/build (npm prestart/prebuild). It writes only git-ignored files:
//   1. versioned_docs/version-<v>/ + versioned_sidebars/: each released docs version (versions.json), materialised from
//      a git ref: by default ("auto" in version-refs.json) the newest release tag of that line (0.2 -> the highest of
//      v0.2, v0.2.1, ...; a pre-release like v0.2-rc1 only while there is no final release), so a patch release
//      refreshes its docs with no extra step. version-refs.json may instead name any ref, and
//      WPERFK_DOCS_REF_<v with . as _> (e.g. WPERFK_DOCS_REF_0_2) overrides both. When there is no such ref (or no
//      git), the working-tree ../docs is used and a warning says so. "next" is ../docs itself, read in place.
//   2. .site-meta.json: what each version was built from (read by docusaurus.config.mjs for source links).
//   3. static/CNAME: only when WPERFK_SITE_CNAME is set; otherwise any stale one is removed.
// To publish a release's docs as their own version: add "X.Y" to the front of versions.json once vX.Y is tagged.
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const SITE = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const REPO = path.resolve(SITE, '..');
const DOCS = path.join(REPO, 'docs');

export function refEnvName(version) {
  return 'WPERFK_DOCS_REF_' + version.replace(/[^A-Za-z0-9]/g, '_');
}

export function validCname(v) {
  return /^(?=.{1,253}$)(?!-)[a-z0-9-]{1,63}(?<!-)(\.(?!-)[a-z0-9-]{1,63}(?<!-))+$/i.test(v);
}

/** Pure: { nums, pre } of a release tag (v0.2.1 -> [0,2,1], ''; v0.1-alpha -> [0,1], 'alpha'), or null. */
export function parseTag(tag) {
  const m = /^v?(\d+(?:\.\d+)*)(?:-([0-9A-Za-z.-]+))?$/.exec(tag.trim());
  return m ? { nums: m[1].split('.').map(Number), pre: m[2] || '' } : null;
}

/** Pure: -1/0/1 for two parsed tags. Missing parts are 0; a pre-release sorts before its release (semver). */
export function compareTags(a, b) {
  for (let i = 0; i < Math.max(a.nums.length, b.nums.length); i++) {
    const d = (a.nums[i] || 0) - (b.nums[i] || 0);
    if (d) return Math.sign(d);
  }
  if (a.pre === b.pre) return 0;
  if (!a.pre) return 1;
  if (!b.pre) return -1;
  return a.pre.localeCompare(b.pre, 'en', { numeric: true }) < 0 ? -1 : 1;
}

/** Pure: the newest release tag of a version line, or null: "0.2" -> "v0.2.1" over "v0.2"; "0.1" -> "v0.1-alpha". */
export function newestPatchTag(version, tags) {
  const line = version.split('.').map(Number);
  let best = null;
  for (const t of tags) {
    const p = parseTag(t);
    if (!p || p.nums.length < line.length || p.nums.length > line.length + 1) continue;
    if (!line.every((n, i) => p.nums[i] === n)) continue;
    if (!best || compareTags(p, best.p) > 0) best = { t: t.trim(), p };
  }
  return best ? best.t : null;
}

function git(args, opts = {}) {
  return execFileSync('git', ['-C', REPO, ...args], { stdio: ['ignore', 'pipe', 'ignore'], ...opts });
}

function listTags() {
  try {
    return git(['tag', '--list']).toString().split('\n').filter(Boolean);
  } catch {
    return [];
  }
}

function resolveRef(ref) {
  try {
    return git(['rev-parse', '--verify', '--quiet', ref + '^{commit}']).toString().trim();
  } catch {
    return null;
  }
}

function materialise(version, ref) {
  const dest = path.join(SITE, 'versioned_docs', 'version-' + version);
  fs.rmSync(dest, { recursive: true, force: true });
  fs.mkdirSync(dest, { recursive: true });
  const sha = ref ? resolveRef(ref) : null;
  if (sha) {
    const tmp = fs.mkdtempSync(path.join(SITE, '.snap-'));
    try {
      const tar = git(['archive', '--format=tar', sha, 'docs'], { maxBuffer: 1 << 30 });
      execFileSync('tar', ['-x', '-C', tmp], { input: tar });
      fs.cpSync(path.join(tmp, 'docs'), dest, { recursive: true });
    } finally {
      fs.rmSync(tmp, { recursive: true, force: true });
    }
    console.log(`[prepare] docs ${version}: git ${ref} (${sha.slice(0, 12)})`);
    return { source: 'git', ref, sha };
  }
  fs.cpSync(DOCS, dest, { recursive: true });
  console.warn(`[prepare] WARNING docs ${version}: ref "${ref}" not found; using the working-tree docs/ instead`);
  return { source: 'worktree', ref: null, sha: null };
}

export function main(env = process.env) {
  const versions = JSON.parse(fs.readFileSync(path.join(SITE, 'versions.json'), 'utf8'));
  const refs = JSON.parse(fs.readFileSync(path.join(SITE, 'version-refs.json'), 'utf8'));
  const meta = { versions: {} };
  fs.rmSync(path.join(SITE, 'versioned_docs'), { recursive: true, force: true });
  fs.rmSync(path.join(SITE, 'versioned_sidebars'), { recursive: true, force: true });
  if (versions.length) fs.mkdirSync(path.join(SITE, 'versioned_sidebars'), { recursive: true });
  for (const v of versions) {
    const configured = env[refEnvName(v)] || refs[v] || 'auto';
    const ref = configured === 'auto' ? newestPatchTag(v, listTags()) || `v${v} or v${v}.x (no release tag yet)` : configured;
    meta.versions[v] = materialise(v, ref);
    fs.writeFileSync(
      path.join(SITE, 'versioned_sidebars', `version-${v}-sidebars.json`),
      JSON.stringify({ docs: [{ type: 'autogenerated', dirName: '.' }] }, null, 2) + '\n',
    );
  }
  if (!versions.length) console.log('[prepare] no released docs version yet: docs/ is the only version');
  fs.writeFileSync(path.join(SITE, '.site-meta.json'), JSON.stringify(meta, null, 2) + '\n');

  const cnamePath = path.join(SITE, 'static', 'CNAME');
  const cname = (env.WPERFK_SITE_CNAME || '').trim();
  if (cname) {
    if (!validCname(cname)) throw new Error(`WPERFK_SITE_CNAME is not a host name: ${cname}`);
    fs.writeFileSync(cnamePath, cname + '\n');
    console.log(`[prepare] static/CNAME: ${cname}`);
  } else {
    fs.rmSync(cnamePath, { force: true });
  }
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) main();
