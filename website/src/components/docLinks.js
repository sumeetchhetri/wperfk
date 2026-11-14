import { useLatestVersion } from '@docusaurus/plugin-content-docs/client';

/** URL of a doc in the latest released version by doc id (honours slugs), or the docs home when it is not there. */
export function useDocPath() {
  const v = useLatestVersion();
  const home = (v.docs.find((d) => d.id === v.mainDocId) || v.docs[0] || { path: v.path }).path;
  return (id) => {
    if (!id) return home;
    const d = v.docs.find((x) => x.id === id);
    return d ? d.path : home;
  };
}
