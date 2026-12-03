(() => {
  'use strict';
  const repository = 'afawfawffaf/lume-desktop';
  const marker = '<!-- lume-complete-runtime: mpv -->';
  const completeName = /(?:LumeSetup|Lume-(?:Complete|Full|Portable)-x64).+\.(?:exe|zip)$/i;
  const excludedName = /(?:update|hotfix|source|sha256)/i;
  const $ = id => document.getElementById(id);
  const formatSize = bytes => new Intl.NumberFormat('zh-CN', {
    style: 'unit', unit: 'megabyte', unitDisplay: 'short', maximumFractionDigits: 1
  }).format(bytes / 1024 / 1024);

  async function latestCompleteRelease() {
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
      $('release-title').textContent = '完整公开版本正在准备';
      return;
    }
    const { release, asset } = result;
    $('release-title').textContent = `当前公开版本：${release.name || release.tag_name}`;
    $('release-note').textContent = '这是可直接使用的 Windows x64 完整版本，动态壁纸所需的 mpv 运行时已包含在内。';
    const download = $('download');
    download.textContent = asset.name.toLowerCase().endsWith('.exe') ? '下载 Windows x64 安装包' : '下载 Windows x64 完整便携版';
    download.href = asset.browser_download_url;
    download.classList.remove('disabled');
    download.removeAttribute('aria-disabled');
    $('asset-name').textContent = asset.name;
    $('asset-size').textContent = formatSize(asset.size);
    $('release-details').hidden = false;
    $('release-notes').href = release.html_url;
  }).catch(() => {
    $('release-title').textContent = '暂时无法检查公开版本';
    $('release-note').textContent = '请稍后重试，或前往 Releases。只下载明确标注包含 mpv 运行时的完整 x64 版本。';
  });
})();
