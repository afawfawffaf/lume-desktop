(() => {
  'use strict';
  const repository = 'afawfawffaf/lume-desktop';
  const marker = '<!-- lume-complete-runtime: mpv -->';
  const completeName = /(?:LumeSetup|Lume-(?:Complete|Full|Portable)-x64).+\.(?:exe|zip)$/i;
  const excludedName = /(?:update|hotfix|source|sha256)/i;
  const $ = id => document.getElementById(id);
  const setUnavailable = (title, note, button) => {
    $('release-card').classList.remove('loading', 'ready');
    $('release-card').classList.add('unavailable');
    $('release-title').textContent = title;
    $('release-note').textContent = note;
    $('download').querySelector('span').textContent = button;
    $('release-details').hidden = true;
  };
  const formatSize = bytes => new Intl.NumberFormat('zh-CN', {
    style: 'unit', unit: 'megabyte', unitDisplay: 'short', maximumFractionDigits: 1
  }).format(bytes / 1024 / 1024);

  async function latestCompleteRelease() {
    const local = await fetch('./release.json', { cache: 'no-store' });
    if (local.ok) {
      const published = await local.json();
      if (published && published.tag && published.asset && completeName.test(published.asset.name) &&
          !excludedName.test(published.asset.name) && published.runtime === 'mpv') {
        return {
          release: { name: published.name, tag_name: published.tag, html_url: published.releaseUrl },
          asset: { name: published.asset.name, size: published.asset.size,
            browser_download_url: published.asset.downloadUrl }
        };
      }
    }
    const response = await fetch(`https://api.github.com/repos/${repository}/releases?per_page=20`, {
      headers: { Accept: 'application/vnd.github+json' }
    });
    if (!response.ok) throw new Error(`GitHub ${response.status}`);
    const releases = await response.json();
    for (const release of releases) {
      if (release.draft || release.prerelease || !String(release.body || '').includes(marker)) continue;
      const asset = release.assets.find(item => completeName.test(item.name) && !excludedName.test(item.name));
      if (asset) return { release, asset };
    }
    return null;
  }

  latestCompleteRelease().then(result => {
    if (!result) {
      setUnavailable('完整公开版本正在准备',
        '完整安装包通过 mpv 运行时与干净环境验证后，会在这里开放一键下载。', '尚未开放下载');
      return;
    }
    const { release, asset } = result;
    $('release-card').classList.remove('loading', 'unavailable');
    $('release-card').classList.add('ready');
    $('release-title').textContent = `当前公开版本：${release.name || release.tag_name}`;
    $('release-note').textContent = '这是可直接使用的 Windows x64 完整版本，动态壁纸所需的 mpv 运行时已包含在内。';
    const download = $('download');
    download.querySelector('span').textContent = asset.name.toLowerCase().endsWith('.exe') ? '下载 Windows x64 安装包' : '下载 Windows x64 完整便携版';
    download.href = asset.browser_download_url;
    download.classList.remove('disabled');
    download.removeAttribute('aria-disabled');
    $('asset-name').textContent = asset.name;
    $('asset-size').textContent = formatSize(asset.size);
    $('release-details').hidden = false;
    $('release-notes').href = release.html_url;
  }).catch(() => {
    setUnavailable('完整版本正在准备',
      '当前还没有通过完整运行时验证的公开安装包。准备完成后，下载按钮会自动开放。', '尚未开放下载');
  });
})();
