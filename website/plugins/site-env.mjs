// Pure: the site settings that come from the environment (see docusaurus.config.mjs for the variables).

export function normaliseBase(b) {
  const s = (b || '/').trim().replace(/^\/+|\/+$/g, '');
  return s ? '/' + s + '/' : '/';
}

export function normaliseOrigin(u) {
  const s = u.trim().replace(/\/+$/, '');
  if (!/^https?:\/\/[^/\s]+$/i.test(s)) throw new Error(`WPERFK_SITE_URL must be an origin like https://host (no path): ${u}`);
  return s;
}

/** Release tags are v<version> (v0.1-alpha, v0.2.0); pages show the version without the v. */
export function releaseVersion(v) {
  return (v || '').trim().replace(/^v(?=\d)/, '');
}

export function siteEnv(env) {
  return {
    siteUrl: normaliseOrigin(env.WPERFK_SITE_URL || 'https://sumeetchhetri.github.io'),
    baseUrl: normaliseBase(env.WPERFK_SITE_BASE ?? '/wperfk/'), // set but empty = the root
    repoUrl: (env.WPERFK_REPO_URL || 'https://github.com/sumeetchhetri/wperfk').trim().replace(/\/+$/, ''),
    release: releaseVersion(env.WPERFK_RELEASE_VERSION) || '0.1-alpha',
  };
}
