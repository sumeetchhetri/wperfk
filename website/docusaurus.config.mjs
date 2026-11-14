// wperfk website (Docusaurus 3). Docs are read in place from ../docs ("next") plus one materialised snapshot per
// released version listed in versions.json (see scripts/prepare.mjs). With no released version yet, ../docs is the
// only version. Site URL, base path and custom domain come from the environment:
//   WPERFK_SITE_URL    origin, default https://sumeetchhetri.github.io (the GitHub Pages project site)
//   WPERFK_SITE_BASE   base path, default /wperfk/ (set but empty: /)
//   WPERFK_SITE_CNAME  custom domain; prepare.mjs writes static/CNAME only when it is set
//   WPERFK_REPO_URL    source links, default https://github.com/sumeetchhetri/wperfk
//   WPERFK_RELEASE_VERSION  the release the Downloads page names (a tag, with or without the v), default 0.1-alpha
// No analytics, no third-party scripts or fonts: search is local (@easyops-cn/docusaurus-search-local).
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { themes as prismThemes } from 'prism-react-renderer';
import remarkRepoLinks, { gitStat } from './plugins/remark-repo-links.mjs';
import { siteEnv } from './plugins/site-env.mjs';

const SITE = path.dirname(fileURLToPath(import.meta.url));
const REPO = path.resolve(SITE, '..');

const { siteUrl, baseUrl, repoUrl, release } = siteEnv(process.env);
const branch = 'main';

const metaFile = path.join(SITE, '.site-meta.json');
if (!fs.existsSync(metaFile)) {
  throw new Error('website/.site-meta.json is missing: run "npm run prepare-site" (npm start/build run it for you)');
}
const meta = JSON.parse(fs.readFileSync(metaFile, 'utf8'));
const versions = JSON.parse(fs.readFileSync(path.join(SITE, 'versions.json'), 'utf8'));
const latest = versions[0];

const linkRoots = [
  { dir: path.join(REPO, 'docs'), ref: branch },
  ...versions.map((v) => {
    const sha = meta.versions[v] && meta.versions[v].sha;
    // A snapshot from git checks repository paths at its own commit; a working-tree fallback checks the tree.
    return { dir: path.join(SITE, 'versioned_docs', 'version-' + v), ref: sha || branch, ...(sha && { stat: gitStat(REPO, sha) }) };
  }),
];

// Until a release has its own docs version, ../docs is published as the only version, at /docs.
const docVersions = latest
  ? {
      lastVersion: latest,
      versions: {
        current: { label: 'next', path: 'next', banner: 'unreleased' },
        [latest]: { label: latest, banner: 'none' },
      },
    }
  : { lastVersion: 'current', versions: { current: { label: 'next', path: '', banner: 'none' } } };

/** @type {import('@docusaurus/types').Config} */
const config = {
  title: 'wperfk',
  tagline: 'wrk and wrk2 in one static binary for every OS: CO-correct latency, HTTP/1.1, HTTP/2 and HTTP/3',
  // Icons: favicon.svg follows the browser's theme; favicon.ico is the fallback for browsers without SVG favicons;
  // apple-touch-icon.png and the manifest's icon-192/512.png for home screens.
  headTags: [
    { tagName: 'link', attributes: { rel: 'icon', href: `${baseUrl}img/brand/favicon.ico`, sizes: '32x32' } },
    { tagName: 'link', attributes: { rel: 'icon', href: `${baseUrl}img/brand/favicon.svg`, type: 'image/svg+xml' } },
    { tagName: 'link', attributes: { rel: 'apple-touch-icon', href: `${baseUrl}img/brand/apple-touch-icon.png` } },
    { tagName: 'link', attributes: { rel: 'manifest', href: `${baseUrl}manifest.webmanifest` } },
    { tagName: 'meta', attributes: { name: 'theme-color', content: '#0E1726' } },
  ],
  url: siteUrl,
  baseUrl,
  trailingSlash: false,
  organizationName: 'sumeetchhetri',
  projectName: 'wperfk',

  onBrokenLinks: 'throw',
  onBrokenAnchors: 'throw',
  onDuplicateRoutes: 'throw',
  markdown: {
    format: 'detect', // .md is CommonMark (GitHub-renderable), .mdx is MDX
    hooks: { onBrokenMarkdownLinks: 'throw', onBrokenMarkdownImages: 'throw' },
  },
  i18n: { defaultLocale: 'en', locales: ['en'] },

  customFields: { repoUrl, release, branch },

  plugins: [
    [
      '@docusaurus/plugin-content-docs',
      {
        path: '../docs',
        routeBasePath: 'docs',
        sidebarPath: './sidebars.mjs',
        // wrk2-README.md is wrk2's own README, kept for history: not a wperfk page.
        exclude: ['wrk2-README.md', '**/_*.{js,jsx,ts,tsx,md,mdx}', '**/_*/**', '**/__tests__/**'],
        ...docVersions,
        editUrl: ({ version, docPath }) =>
          version === 'current' ? `${repoUrl}/edit/${branch}/docs/${docPath}` : undefined,
        beforeDefaultRemarkPlugins: [[remarkRepoLinks, { roots: linkRoots, repoRoot: REPO, repoUrl }]],
      },
    ],
    [
      '@docusaurus/plugin-content-blog',
      {
        path: 'blog',
        showReadingTime: true,
        onInlineAuthors: 'throw',
        onUntruncatedBlogPosts: 'ignore',
        feedOptions: { type: ['rss', 'atom'], xslt: false },
      },
    ],
    '@docusaurus/plugin-content-pages',
    '@docusaurus/plugin-sitemap',
    ['./plugins/release-notes.mjs', { dir: path.join(REPO, 'docs', 'release-notes') }],
  ],

  themes: [
    ['@docusaurus/theme-classic', { customCss: './src/css/custom.css' }],
    [
      '@easyops-cn/docusaurus-search-local',
      {
        hashed: true,
        indexDocs: true,
        indexBlog: true,
        indexPages: true,
        docsRouteBasePath: 'docs',
        docsDir: latest ? ['../docs', 'versioned_docs'] : ['../docs'],
        language: ['en'],
        highlightSearchTermsOnTargetPage: true,
      },
    ],
  ],

  themeConfig: {
    image: 'img/brand/wperfk-og.png', // default og:image / twitter:image (1200x630)
    colorMode: { defaultMode: 'light', respectPrefersColorScheme: true },
    navbar: {
      logo: {
        alt: 'wperfk',
        src: 'img/brand/wperfk-logo.svg',
        srcDark: 'img/brand/wperfk-logo-dark.svg',
        width: 118,
        height: 32,
      },
      items: [
        { type: 'docSidebar', sidebarId: 'docs', position: 'left', label: 'Docs' },
        { to: '/downloads', label: 'Downloads', position: 'left' },
        { to: '/benchmarks', label: 'Benchmarks', position: 'left' },
        { to: '/release-notes', label: 'Release notes', position: 'left' },
        { to: '/blog', label: 'Blog', position: 'left' },
        ...(latest ? [{ type: 'docsVersionDropdown', position: 'right' }] : []),
        { href: 'https://sumeetchhetri.github.io/gatf/', label: 'GATF', position: 'right' },
        { href: repoUrl, label: 'GitHub', position: 'right' },
      ],
    },
    footer: {
      style: 'dark',
      links: [
        {
          title: 'Use',
          items: [
            { label: 'Downloads', to: '/downloads' },
            { label: 'Benchmarks', to: '/benchmarks' },
            { label: 'Release notes', to: '/release-notes' },
          ],
        },
        {
          title: 'Project',
          items: [
            { label: 'Source', href: repoUrl },
            { label: 'Issues', href: repoUrl + '/issues' },
            { label: 'Releases', href: repoUrl + '/releases' },
            { label: 'Blog', to: '/blog' },
          ],
        },
        {
          title: 'Related',
          items: [
            { label: 'GATF', href: 'https://sumeetchhetri.github.io/gatf/' },
            { label: 'wrk', href: 'https://github.com/wg/wrk' },
            { label: 'wrk2', href: 'https://github.com/giltene/wrk2' },
          ],
        },
      ],
      copyright: 'Copyright © 2026 Sumeet Chhetri. Apache License 2.0. Based on wrk2 (Gil Tene, Mike Barker) and wrk (Will Glozer).',
    },
    prism: {
      theme: prismThemes.github,
      darkTheme: prismThemes.dracula,
      additionalLanguages: ['lua', 'bash', 'powershell', 'json', 'ini', 'http'],
    },
  },
};

export default config;
