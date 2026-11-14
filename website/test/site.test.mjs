import { test } from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { rewriteRepoLink, imageOutsideDocs, gitStat } from '../plugins/remark-repo-links.mjs';
import { describe, byOrder } from '../plugins/release-notes.mjs';
import { siteEnv, normaliseBase, releaseVersion } from '../plugins/site-env.mjs';
import { validCname, refEnvName, newestPatchTag, parseTag, compareTags } from '../scripts/prepare.mjs';

const REPO = '/r';
const ROOTS = [
  { dir: '/r/docs', ref: 'main' },
  { dir: '/r/website/versioned_docs/version-0.2', ref: 'abc123' },
];
const FS = { '/r/scripts': 'dir', '/r/scripts/post.lua': 'file', '/r/README.md': 'file', '/r/docs/guide': 'dir' };
const stat = (p) => FS[p.replace(/\/$/, '')] || null;
const rw = (url, from) => rewriteRepoLink(url, from, ROOTS, REPO, 'https://github.com/o/w/', stat);

test('repository paths outside docs/ go to GitHub at the version ref', () => {
  assert.equal(rw('../scripts/', '/r/docs/intro.md'), 'https://github.com/o/w/tree/main/scripts');
  assert.equal(rw('../../scripts/post.lua', '/r/docs/how-to/x.md'), 'https://github.com/o/w/blob/main/scripts/post.lua');
  assert.equal(rw('../README.md#install', '/r/docs/a.md'), 'https://github.com/o/w/blob/main/README.md#install');
  assert.equal(rw('../scripts/', '/r/website/versioned_docs/version-0.2/a.md'), 'https://github.com/o/w/tree/abc123/scripts');
});

test('docs pages, anchors, absolute and external URLs, and missing paths are left for Docusaurus to check', () => {
  for (const u of ['cli.md', 'x.md#a', '#a', '/docs/x', 'https://e.org', 'mailto:a@b', '../missing/', '../../../etc', '']) {
    assert.equal(rw(u, '/r/docs/reference/index.md'), null, u);
  }
  assert.equal(rw('guide/', '/r/docs/a.md'), null, 'a folder inside docs is a docs route');
  assert.equal(rewriteRepoLink('../x', '/elsewhere/a.md', ROOTS, REPO, 'https://g', stat), null, 'not a docs file');
});

test('a snapshot checks repository paths at its own ref, not in the working tree', () => {
  const atRef = { scripts: 'dir' };
  const roots = [{ dir: '/r/website/versioned_docs/version-0.2', ref: 'abc123', stat: (rel) => atRef[rel] || null }];
  const from = '/r/website/versioned_docs/version-0.2/a.md';
  assert.equal(rewriteRepoLink('../scripts/', from, roots, REPO, 'https://g', () => null), 'https://g/tree/abc123/scripts');
  assert.equal(rewriteRepoLink('../README.md', from, roots, REPO, 'https://g', () => 'file'), null, 'absent at the ref');
});

const REPO_ROOT = path.resolve(new URL('../..', import.meta.url).pathname);
const IN_GIT = fs.existsSync(path.join(REPO_ROOT, '.git'));

test('gitStat reads the commit (this repository)', { skip: !IN_GIT && 'not a git checkout' }, () => {
  const st = gitStat(REPO_ROOT, 'HEAD');
  assert.equal(st('src'), 'dir');
  assert.equal(st('Makefile'), 'file');
  assert.equal(st('no/such/path'), null);
  assert.equal(gitStat(REPO_ROOT, 'no-such-ref-xyz')('Makefile'), null);
});

test('images must live under docs/, in every version', () => {
  assert.equal(imageOutsideDocs('img/a.png', '/r/docs/guide/x.md', ROOTS), null);
  assert.match(imageOutsideDocs('../../bench/a.png', '/r/docs/g/x.md', ROOTS), /outside docs\//);
  for (const u of ['https://e.org/a.png', '/img/a.png', 'data:image/png;base64,AA']) assert.equal(imageOutsideDocs(u, '/r/docs/x.md', ROOTS), null, u);
});

test('release-note titles and order', () => {
  assert.deepEqual(describe('---\ntitle: Next release (unreleased)\nsidebar_position: 1\n---\n\n# Next\n\nEverything on main.\n', 'f'),
    { title: 'Next release (unreleased)', summary: 'Everything on main.', position: 1 });
  assert.deepEqual(describe('# 0.1-alpha\n\nThe **first** [release](x.md).\n', 'f'), { title: '0.1-alpha', summary: 'The first release.', position: null });
  const n = [{ file: '0.1-alpha.md', position: 2 }, { file: 'unreleased.md', position: 1 }, { file: '0.3.md', position: null }].sort(byOrder);
  assert.deepEqual(n.map((x) => x.file), ['unreleased.md', '0.1-alpha.md', '0.3.md']);
});

test('site settings from env', () => {
  assert.deepEqual(siteEnv({}), {
    siteUrl: 'https://sumeetchhetri.github.io',
    baseUrl: '/wperfk/',
    repoUrl: 'https://github.com/sumeetchhetri/wperfk',
    release: '0.1-alpha',
  });
  const e = siteEnv({ WPERFK_SITE_URL: 'https://wperfk.example.org/', WPERFK_SITE_BASE: '/', WPERFK_RELEASE_VERSION: 'v0.2.1' });
  assert.equal(e.siteUrl, 'https://wperfk.example.org');
  assert.equal(e.baseUrl, '/');
  assert.equal(e.release, '0.2.1', 'a tag name loses its v');
  assert.equal(siteEnv({ WPERFK_SITE_BASE: '' }).baseUrl, '/', 'set but empty = root');
  assert.equal(normaliseBase('docs'), '/docs/');
  assert.equal(normaliseBase('//a/b//'), '/a/b/');
  assert.equal(releaseVersion('v0.1-alpha'), '0.1-alpha');
  assert.equal(releaseVersion('version'), 'version', 'only a v before a digit is a tag prefix');
  assert.throws(() => siteEnv({ WPERFK_SITE_URL: 'https://h/path' }), /origin/);
  assert.throws(() => siteEnv({ WPERFK_SITE_URL: 'h.org' }), /origin/);
});

test('release tags parse and order like semver', () => {
  assert.deepEqual(parseTag('v0.2.1'), { nums: [0, 2, 1], pre: '' });
  assert.deepEqual(parseTag('v0.1-alpha'), { nums: [0, 1], pre: 'alpha' });
  assert.deepEqual(parseTag('0.2'), { nums: [0, 2], pre: '' });
  for (const bad of ['docs-0.2', 'vx', '', 'v0..1']) assert.equal(parseTag(bad), null, bad);
  const c = (a, b) => compareTags(parseTag(a), parseTag(b));
  assert.equal(c('v0.2.10', 'v0.2.9'), 1, 'numeric, not string order');
  assert.equal(c('v0.2', 'v0.2.0'), 0);
  assert.equal(c('v0.2-rc1', 'v0.2'), -1, 'a pre-release precedes its release');
  assert.equal(c('v0.2-rc2', 'v0.2-rc10'), -1);
});

test('a released docs version follows the newest tag of its line', () => {
  assert.equal(newestPatchTag('0.2', ['v0.2', 'v0.2.1', 'v0.1-alpha', 'v0.3']), 'v0.2.1');
  assert.equal(newestPatchTag('0.2', ['v0.2.9', 'v0.2.10']), 'v0.2.10');
  assert.equal(newestPatchTag('0.2', ['v0.2-rc1']), 'v0.2-rc1', 'a pre-release until the release exists');
  assert.equal(newestPatchTag('0.2', ['v0.2-rc1', 'v0.2']), 'v0.2');
  assert.equal(newestPatchTag('0.1', ['v0.1-alpha', 'v0.10']), 'v0.1-alpha', '0.10 is another line');
  assert.equal(newestPatchTag('0.2', ['v0.2.1.1', 'v0.3', 'docs-0.2']), null);
  assert.equal(newestPatchTag('0.2', []), null);
});

test('CNAME validation and ref env names', () => {
  assert.ok(validCname('wperfk.example.org'));
  for (const bad of ['bad host', 'localhost', '-a.org', 'a-.org', 'a.org/x', 'https://a.org', 'a..org']) assert.ok(!validCname(bad), bad);
  assert.equal(refEnvName('0.2'), 'WPERFK_DOCS_REF_0_2');
});

test('the Downloads page names the newest release tag', async () => {
  const { latest } = await import('../scripts/latest-release.mjs');
  assert.equal(latest(['v0.1-alpha', 'v0.2-rc1', 'v0.2', 'v0.1.5', 'docs-x']), 'v0.2');
  assert.equal(latest(['v0.1-alpha']), 'v0.1-alpha');
  assert.equal(latest([]), null);
});
