import React from 'react';
import Link from '@docusaurus/Link';
import Layout from '@theme/Layout';
import CodeBlock from '@theme/CodeBlock';
import useDocusaurusContext from '@docusaurus/useDocusaurusContext';
import { useDocPath } from '../components/docLinks';

// Asset names are the ones .github/workflows/release.yml uploads for every v* tag (tools/package.sh names them).
export function assets(repoUrl, version) {
  const tag = 'v' + version;
  const file = (p) => `wperfk_${version}_${p}`;
  const dl = (name) => `${repoUrl}/releases/download/${tag}/${name}`;
  const row = (p, os, what) => ({ name: file(p), href: dl(file(p)), os, what });
  return {
    tag,
    releases: `${repoUrl}/releases`,
    release: `${repoUrl}/releases/tag/${tag}`,
    files: [
      row('linux_amd64.tar.gz', 'Linux x86-64', 'Fully static (musl): any distribution, glibc or musl'),
      row('linux_arm64.tar.gz', 'Linux ARM64', 'Fully static (musl): any distribution, glibc or musl'),
      row('darwin_universal.tar.gz', 'macOS', 'One binary for Intel and Apple Silicon, macOS 11 and later'),
      row('darwin_arm64.tar.gz', 'macOS Apple Silicon', 'macOS 11 and later'),
      row('darwin_amd64.tar.gz', 'macOS Intel', 'macOS 11 and later'),
      row('windows_amd64.zip', 'Windows x64', 'Windows 10 / Server 2016 and later; system DLLs only'),
      row('windows_arm64.zip', 'Windows ARM64', 'Windows 10 / Server 2016 and later; system DLLs only'),
      row('freebsd_amd64.tar.gz', 'FreeBSD x86-64', 'FreeBSD 14 and later (tier 2: published when its build passes)'),
      { name: file('checksums.txt'), href: dl(file('checksums.txt')), os: 'All', what: 'SHA-256 of every archive (sha256sum format)' },
    ],
  };
}

export default function Downloads() {
  const { siteConfig } = useDocusaurusContext();
  const { repoUrl, release } = siteConfig.customFields;
  const docPath = useDocPath();
  const a = assets(repoUrl, release);
  return (
    <Layout title="Downloads" description={`Download wperfk ${release}: static binaries for Linux, macOS, Windows and FreeBSD`}>
      <main className="container margin-vert--lg">
        <h1>Download wperfk {release}</h1>
        <p>
          Every archive holds one static binary (<code>wperfk</code>, or <code>wperfk.exe</code> on Windows) with LICENSE,
          NOTICE and README at its root. Nothing else to install. Details per platform, HTTP/3 included, are in{' '}
          <Link to={docPath('reference/platforms')}>Platforms and release assets</Link>.
        </p>

        <h2 id="assets">Release assets ({a.tag})</h2>
        <table>
          <thead>
            <tr>
              <th>File</th>
              <th>For</th>
              <th>Notes</th>
            </tr>
          </thead>
          <tbody>
            {a.files.map((f) => (
              <tr key={f.name}>
                <td>
                  <a href={f.href}>{f.name}</a>
                </td>
                <td>{f.os}</td>
                <td>{f.what}</td>
              </tr>
            ))}
          </tbody>
        </table>
        <p>
          Every release and its notes: <a href={a.release}>{a.tag} on GitHub</a> · <a href={a.releases}>all releases</a>.
        </p>

        <h2 id="install">Install</h2>
        <p>macOS / Linux:</p>
        <CodeBlock language="bash">{`curl -fLO ${a.files[0].href}   # pick your platform's archive
tar -xzf ${a.files[0].name}
./wperfk -v`}</CodeBlock>
        <p>Windows (PowerShell):</p>
        <CodeBlock language="powershell">{`Invoke-WebRequest ${a.files[5].href} -OutFile wperfk.zip
Expand-Archive wperfk.zip -DestinationPath wperfk
.\\wperfk\\wperfk.exe -v`}</CodeBlock>
        <p>
          From the first stable release, package managers too: Homebrew (<code>brew tap sumeetchhetri/wperfk {repoUrl}</code>,
          then <code>brew install wperfk</code>), Scoop and winget. See{' '}
          <Link to={docPath('guide/getting-started/install')}>Install</Link>.
        </p>

        <h2 id="verify">Verify</h2>
        <CodeBlock language="bash">{`sha256sum -c --ignore-missing ${a.files[a.files.length - 1].name}
gh attestation verify ${a.files[0].name} --repo sumeetchhetri/wperfk`}</CodeBlock>

        <h2 id="source">From source</h2>
        <CodeBlock language="bash">{`git clone ${repoUrl}.git
cd wperfk
git submodule update --init
make`}</CodeBlock>
        <p>
          Build options (static builds, HTTP/3, Windows) are in <Link to={docPath('how-to/build-from-source')}>Build from source</Link>.
        </p>
      </main>
    </Layout>
  );
}
