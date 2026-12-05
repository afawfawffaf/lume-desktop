# -*- coding: utf-8 -*-
"""
Lume -> LX Music 一键同步（由 Lume 原生侧调用，不面向用户直接运行）

做的事：
  1. 读 LX 的 lx.data.db，取出指定歌单
  2. 逐首从解析站拿真实地址并下载（已存在的跳过）
  3. 写同名 .lrc
  4. 缺少内嵌封面时补齐同名 .cover.jpg / .cover.png，不改写音频
  5. 把 .m4a/.aac 统一转成 192k mp3（保留封面）

进度通过 stdout 逐行输出，供 Lume 读取：
  LVP  {"stage":"download","done":3,"total":99}
  LVEND {"ok":99,"fail":0,"skip":0,"converted":12,"total":99}
  失败时：LVEND {"ok":0,"fail":0,"skip":0,"converted":0,"total":0,"error":"..."}
"""
import base64
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import re
import sqlite3
import subprocess
import sys
import tempfile
import threading
import time
import unicodedata
import urllib.error
import urllib.parse
import urllib.request

# 不再内置某个人的歌单：别人的机器上没有它，留空时明确报错比同步错歌单好。
DEFAULT_LIST = ''
DEFAULT_OUT = str(Path.home() / 'Music' / 'Lume' / 'LX')
# 解析站：把 {src} {id} {level} 替换成对应值后请求，返回音频地址。
# 这不是官方渠道，随时可能失效，所以允许用户换掉：命令行 --resolver 优先，
# 其次是脚本同目录 lxsync-config.json 里的 resolver 字段。
# 留空则该功能不可用，会直接报错而不是静默失败。
RESOLVER = ''
UA = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64)'
AUDIO_EXT = ('.mp3', '.m4a', '.flac', '.aac', '.ogg')
CONVERT_EXT = ('.m4a', '.aac')
# 1 means the resolution requests run one at a time. Measured against the service
# this repository points at: 4 workers resolved 69% of a 109-track playlist, 2
# workers 63%, and one-at-a-time with a gap between requests 77%. The service
# throttles bursts, so asking faster loses more than it gains; the downloads
# themselves are what take the time, and they still happen inline.
WORKERS = 1

lock = threading.Lock()

CONFIG_NAME = 'lxsync-config.json'


def load_config(path=None):
    """读取脚本同目录的配置；缺失或损坏都当作没有配置，不报错。"""
    if path is None:
        path = os.path.join(os.path.dirname(os.path.abspath(__file__)), CONFIG_NAME)
    try:
        with open(path, 'r', encoding='utf-8') as f:
            value = json.load(f)
        return value if isinstance(value, dict) else {}
    except Exception:
        return {}
done = 0
total = 0
# 本 fork：失败的曲目名，随 LVEND 一起报回，便于定位哪几首取不到地址。
failed_titles = []


def emit(prefix, payload):
    try:
        sys.stdout.write(prefix + ' ' + json.dumps(payload, ensure_ascii=False) + '\n')
        sys.stdout.flush()
    except Exception:
        pass


def progress(stage, extra=None):
    payload = {'stage': stage, 'done': done, 'total': total}
    if extra:
        payload.update(extra)
    emit('LVP', payload)


def db_path():
    return os.path.join(os.environ.get('APPDATA', ''), 'lx-music-desktop', 'LxDatas', 'lx.data.db')


def list_playlists(conn):
    # Default collections are stored in music_info but may have no my_list row.
    return conn.execute("""select m.listId as id,
        coalesce(l.name, case m.listId when 'default' then '默认列表'
        when 'love' then '我的收藏' when 'temp' then '临时列表' else m.listId end) as name,
        count(*) as songs from my_list_music_info m
        left join my_list l on l.id=m.listId
        group by m.listId order by songs desc limit 200""").fetchall()


def discover_list(conn):
    rows = list_playlists(conn)
    if not rows:
        return None
    return rows[0]['id'], rows[0]['name'], rows[0]['songs']


def open_db(path=None):
    path = path or db_path()
    if not os.path.exists(path):
        # Two cases with one message: the program is not installed, or it is but
        # has never been opened (LX creates the database on first run).
        raise RuntimeError('missing-lx-db')
    conn = sqlite3.connect(Path(path).resolve().as_uri() + '?mode=ro', uri=True, timeout=10)
    conn.row_factory = sqlite3.Row
    return conn


def sanitize(name):
    s = re.sub(r'[\\/:*?"<>|\r\n\t]', '_', name or '').strip().strip('.')
    return s[:120] or 'unknown'


def legacy_names(rows):
    """Give every row a file name that no other row in the same playlist claims.

    The resolver hands out the same song from several albums (different songIds,
    identical title and singer), and "title - singer" alone would let the second
    download overwrite the first. Only the colliding rows grow an album suffix,
    so the ordinary case keeps the short, predictable name.
    """
    bases = []
    for row in rows:
        title = row['name']
        singer = row['singer'] or ''
        bases.append(sanitize('%s - %s' % (title, singer) if singer else title))

    groups = {}
    for index, base in enumerate(bases):
        groups.setdefault(base.lower(), []).append(index)
    for members in groups.values():
        if len(members) < 2:
            continue
        for index in members:
            try:
                album = (json.loads(rows[index]['meta'] or '{}').get('albumName') or '').strip()
            except Exception:
                album = ''
            if album and sanitize(album).lower() != bases[index].lower():
                bases[index] = sanitize('%s (%s)' % (bases[index], album))
            else:
                bases[index] = sanitize('%s (%s)' % (bases[index], rows[index]['source']))

    # Two albums with the same name would collide again; the playlist order is
    # stable, so a counter keeps those apart without touching anything else.
    seen = {}
    for index, base in enumerate(bases):
        key = base.lower()
        seen[key] = seen.get(key, 0) + 1
        if seen[key] > 1:
            bases[index] = sanitize('%s %d' % (base, seen[key]))
    return bases


def track_key(row):
    """LX IDs are scoped to a provider; playlist membership is not identity."""
    try:
        meta = json.loads(row['meta'] or '{}')
    except (ValueError, TypeError):
        meta = {}
    ident = meta.get('songId') if isinstance(meta, dict) else None
    return json.dumps([row['source'], str(ident or row['id'])], ensure_ascii=False)


def plan_names(rows, out_dir, remember=False):
    """Keep a recording's name across playlist changes and repeated imports.

    Adopt unambiguous legacy files without renaming them. Persist reservations
    only for audio sync; lyric-only runs never create an audio sync index.
    """
    index_path = os.path.join(out_dir, '.lume-lx-audio-index.json')
    try:
        with open(index_path, encoding='utf-8') as stream:
            saved = json.load(stream)
    except FileNotFoundError:
        saved = {}
    # A malformed index must not silently discard reservations and redownload.
    if not isinstance(saved, dict):
        raise ValueError('invalid-audio-index')
    names = {key: value for key, value in saved.items()
             if isinstance(value, str) and value == sanitize(value)}
    if len(names) != len(saved):
        raise ValueError('invalid-audio-index')
    owners = {value.casefold(): key for key, value in names.items()}
    if len(owners) != len(names):
        raise ValueError('invalid-audio-index')
    legacy = legacy_names(rows)
    short = [sanitize('%s - %s' % (r['name'], r['singer']) if r['singer'] else r['name']) for r in rows]
    groups = {}
    for row, base in zip(rows, short):
        groups.setdefault(base.casefold(), set()).add(track_key(row))
    result = []
    for row, base, old in zip(rows, short, legacy):
        key = track_key(row)
        if key not in names:
            # The old album/source suffix is useful only when it uniquely
            # identifies a row. Never assign an ambiguous short name twice.
            candidates = [base] if len(groups[base.casefold()]) == 1 else []
            if old.casefold() != base.casefold():
                candidates.append(old)
            adopted = next((candidate for candidate in candidates
                            if candidate.casefold() not in owners
                            and existing(os.path.join(out_dir, candidate))), None)
            if adopted:
                name = adopted
            elif base.casefold() not in owners and existing(os.path.join(out_dir, base)):
                # Legacy short name plus several recordings: ownership is
                # unknown. Stop instead of guessing or downloading duplicates.
                raise ValueError('audio-name-conflict')
            elif base.casefold() not in owners and not existing(os.path.join(out_dir, base)):
                name = base
            else:
                suffix = hashlib.sha256(key.encode('utf-8')).hexdigest()[:12]
                name = '%s [%s]' % (base[:100], suffix)
                if name.casefold() in owners:
                    raise ValueError('audio-name-conflict')
                # An unindexed file with this name has unknown ownership.
                if existing(os.path.join(out_dir, name)):
                    raise ValueError('audio-name-conflict')
            names[key] = name
            owners[name.casefold()] = key
        result.append(names[key])
    if remember:
        atomic_text(index_path, json.dumps(names, ensure_ascii=False, indent=2))
    return result


def resolve(src, ident, level):
    url = RESOLVER.format(src=src, id=urllib.parse.quote(str(ident)), level=level)

    class NoRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, *a, **k):
            return None

    opener = urllib.request.build_opener(NoRedirect)
    req = urllib.request.Request(url, headers={'User-Agent': UA})
    try:
        return opener.open(req, timeout=20).headers.get('Location')
    except urllib.error.HTTPError as e:
        return e.headers.get('Location')


def download(url, dest):
    tmp = dest + '.part'
    with urllib.request.urlopen(urllib.request.Request(url, headers={'User-Agent': UA}), timeout=90) as r, \
            open(tmp, 'wb') as f:
        while True:
            chunk = r.read(1 << 16)
            if not chunk:
                break
            f.write(chunk)
    os.replace(tmp, dest)


def audio_seconds(path):
    """用 ffprobe 取真实时长（秒）。取不到返回 0。

    解析站第一次请求有概率返回十几秒的广告音频而不是正片 —— 用户那边
    也是第二次点才听到正片。所以下完要核一次时长，太短就当失败重来。
    """
    try:
        out = subprocess.run(
            ['ffprobe', '-v', 'error', '-show_entries', 'format=duration',
             '-of', 'default=nw=1:nk=1', path],
            capture_output=True, text=True, timeout=30)
        return float((out.stdout or '0').strip() or 0)
    except Exception:
        return 0.0


# 比这个还短的，几乎一定是广告或试听片段。正片一般两分钟以上。
AD_SECONDS = 45.0


def ext_of(url):
    path = urllib.parse.urlparse(url).path.lower()
    for ext in AUDIO_EXT:
        if ext in path:
            return '.m4a' if ext == '.aac' else ext   # 解析站的 .aac 实际是 mp4 容器
    return '.mp3'


def existing(base):
    for ext in AUDIO_EXT:
        if os.path.isfile(base + ext):
            return base + ext
    # Audio imported from other players can use .MP3 / .FLAC on case-sensitive
    # volumes, too. Keep its actual filename for matching lyric sidecars.
    folder, name = os.path.split(base)
    for item in os.scandir(folder):
        stem, ext = os.path.splitext(item.name)
        if item.is_file() and stem.casefold() == name.casefold() and ext.lower() in AUDIO_EXT:
            return item.path
    return None


def has_cover(path):
    # The tag sits at the front for mp3 and near the end for m4a, so the middle
    # of a several-megabyte file never has to be read.
    try:
        size = os.path.getsize(path)
        with open(path, 'rb') as f:
            head = f.read(262144)
            if b'APIC' in head or b'covr' in head:
                return True
            if size > 524288:
                f.seek(-262144, os.SEEK_END)
                return b'APIC' in f.read() or b'covr' in f.read()
            f.seek(len(head))
            return b'APIC' in f.read() or b'covr' in f.read()
    except Exception:
        return True


COVER_SIZE = 320
COVER_QUALITY = 6


def shrink_cover(src):
    """Scales a cover down before embedding.

    Lume keeps every page's artwork in memory against a fixed byte budget, so a
    library of full-size covers runs out of room partway down the list and the
    remaining rows lose their picture. A small cover costs far less than the
    tag it saves.
    """
    small = src + '.small.' + str(os.getpid()) + '.' + str(threading.get_ident()) + '.jpg'
    cmd = ['ffmpeg', '-y', '-loglevel', 'error', '-i', src,
           '-vf', 'scale=%d:%d:force_original_aspect_ratio=decrease' % (COVER_SIZE, COVER_SIZE),
           '-frames:v', '1', '-q:v', str(COVER_QUALITY), small]
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True)
    except Exception:
        return src
    if proc.returncode != 0 or not os.path.exists(small) or os.path.getsize(small) < 512:
        if os.path.exists(small):
            try:
                os.remove(small)
            except Exception:
                pass
        return src
    return small


def embed_cover(path, img):
    # Downloads run on several threads, so the scratch file has to belong to this
    # call alone; a shared name let one thread's cover land in another's track.
    handle, tmp = tempfile.mkstemp(prefix='lume_lx_cover_', suffix='.jpg')
    os.close(handle)
    try:
        with open(tmp, 'wb') as f:
            f.write(img)
    except Exception:
        try:
            os.remove(tmp)
        except Exception:
            pass
        return False
    small = shrink_cover(tmp)
    try:
        return _embed(path, small)
    finally:
        for scratch in {tmp, small}:
            try:
                os.remove(scratch)
            except Exception:
                pass


def _embed(path, tmp):
    ext = os.path.splitext(path)[1].lower()
    out = path + '.embed' + ext
    if ext == '.mp3':
        cmd = ['ffmpeg', '-y', '-loglevel', 'error', '-i', path, '-i', tmp,
               '-map', '0:a', '-map', '1:v', '-c', 'copy', '-id3v2_version', '3',
               '-metadata:s:v', 'title=Album cover',
               '-metadata:s:v', 'comment=Cover (front)', out]
    else:
        cmd = ['ffmpeg', '-y', '-loglevel', 'error', '-i', path, '-i', tmp,
               '-map', '0:a', '-map', '1:v', '-c', 'copy', '-disposition:v', 'attached_pic', out]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if proc.returncode != 0 or not os.path.exists(out):
        if os.path.exists(out):
            try:
                os.remove(out)
            except Exception:
                pass
        return False
    try:
        os.replace(out, path)
    except Exception:
        try:
            os.remove(out)
        except Exception:
            pass
        return False
    return True


def convert(src):
    """把 m4a/aac 转成 192k mp3，成功返回新路径，失败返回 None（保留原文件）。"""
    dest = os.path.splitext(src)[0] + '.mp3'
    cmd = ['ffmpeg', '-y', '-loglevel', 'error', '-i', src, '-map', '0:a']
    if has_cover(src):
        cmd += ['-map', '0:v', '-c:v', 'copy', '-id3v2_version', '3',
                '-metadata:s:v', 'title=Album cover',
                '-metadata:s:v', 'comment=Cover (front)', '-disposition:v', 'attached_pic']
    cmd += ['-c:a', 'libmp3lame', '-b:a', '192k', '-map_metadata', '0', dest]
    # ffmpeg 不是 Lume 的依赖，客户的机器上经常没有。缺它时 subprocess 会在启动
    # 之前就抛 FileNotFoundError（[WinError 2] 系统找不到指定的文件），异常一路
    # 冒到 main()，整轮同步被判定为失败——歌其实已经全部下好了。转码只是可选
    # 步骤，缺工具就保留原文件（m4a 原生端也能播），不要把整轮同步拖垮。
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True)
    except OSError:
        return None
    if proc.returncode != 0 or not os.path.exists(dest) or os.path.getsize(dest) < 1024:
        if os.path.exists(dest):
            try:
                os.remove(dest)
            except Exception:
                pass
        return None
    try:
        os.remove(src)
    except Exception:
        pass
    return dest


def hash_of(meta, quality):
    qualities = meta.get('_qualitys') or {}
    for level in [quality, '320k', '128k', 'flac']:
        h = (qualities.get(level) or {}).get('hash')
        if h:
            return h
    return None


def lookup_cover(meta):
    """Finds a cover for tracks whose playlist entry carries none.

    LX stores only what the list endpoint returned, and some tracks come back
    without a picture. The song-info endpoint knows the album image and can be
    asked with the hash the track already carries.
    """
    hashes = []
    for group in ('_qualitys', 'qualitys'):
        values = meta.get(group) or {}
        if isinstance(values, dict):
            values = values.values()
        elif not isinstance(values, (list, tuple)):
            continue
        for item in values:
            if isinstance(item, dict) and item.get('hash'):
                hashes.append(str(item['hash']))
    if meta.get('hash'):
        hashes.append(str(meta['hash']))
    for h in hashes[:1]:
        url = ('https://m.kugou.com/app/i/getSongInfo.php?cmd=playInfo&hash=' + h)
        try:
            req = urllib.request.Request(url, headers={'User-Agent': UA})
            with urllib.request.urlopen(req, timeout=20) as u:
                info = json.loads(u.read().decode('utf-8', 'replace'))
        except Exception:
            continue
        for key in ('album_img', 'imgUrl'):
            pic = info.get(key)
            if pic:
                return pic.replace('{size}', '480')
    return None


def cover_suffix(data):
    if data.startswith(b'\x89PNG\r\n\x1a\n'):
        return '.cover.png'
    if data.startswith(b'\xff\xd8\xff') and data.rstrip().endswith(b'\xff\xd9'):
        return '.cover.jpg'
    return None


def sync_cover(audio, meta):
    """Supplement missing artwork without rewriting or redownloading audio."""
    if has_cover(audio):
        return 'present'
    base = os.path.splitext(audio)[0]
    limit = 8 * 1024 * 1024
    for suffix in ('.cover.jpg', '.cover.png'):
        try:
            with open(base + suffix, 'rb') as stream:
                data = stream.read(limit + 1)
            if len(data) <= limit and cover_suffix(data):
                return 'present'
        except OSError:
            pass
    pic = meta.get('picUrl') or meta.get('img') or lookup_cover(meta)
    if not isinstance(pic, str) or urllib.parse.urlparse(pic).scheme not in ('http', 'https'):
        return 'missing'
    pic = pic.replace('{size}', '480')
    temporary = None
    try:
        request = urllib.request.Request(pic, headers={'User-Agent': UA})
        with urllib.request.urlopen(request, timeout=20) as response:
            data = response.read(limit + 1)
        suffix = cover_suffix(data)
        if len(data) > limit or not suffix:
            return 'missing'
        handle, temporary = tempfile.mkstemp(prefix='.lume-cover-', suffix='.tmp', dir=os.path.dirname(audio))
        with os.fdopen(handle, 'wb') as stream:
            stream.write(data)
        os.replace(temporary, base + suffix)
        return 'saved'
    except Exception:
        return 'failed'
    finally:
        if temporary and os.path.exists(temporary):
            os.remove(temporary)


def normalized(value):
    return ''.join(c for c in unicodedata.normalize('NFKC', str(value or '')).casefold()
                   if c.isalnum())


def artists(value):
    return {normalized(part) for part in re.split(r'[/&,，、;；]', value or '') if normalized(part)}


def duration_seconds(value):
    try:
        if isinstance(value, str) and ':' in value:
            parts = value.split(':')
            return sum(float(part) * 60 ** i for i, part in enumerate(reversed(parts)))
        seconds = float(value or 0)
        return seconds if 0 < seconds <= 86400 else 0
    except (ValueError, TypeError):
        return 0


def valid_lrc(text):
    if not isinstance(text, str) or len(text.encode('utf-8')) > 256 * 1024:
        return False
    lines = text.splitlines()
    return len(lines) <= 2000 and all(len(line.encode('utf-8')) <= 4096 for line in lines) and any(
        re.match(r'^\s*\[\d{1,4}:[0-5]\d(?:[.:]\d{1,3})?\]', line) and
        re.sub(r'^(?:\s*\[\d{1,4}:[0-5]\d(?:[.:]\d{1,3})?\])+', '',
               re.sub(r'<\d+,\d+>', '', line)).strip() for line in lines)


def fetch_lyric(meta, title, singer, duration=0):
    """Ask Kugou's lyric service when the LX cache has no entry for a track.

    The local cache only covers tracks LX itself has opened, so a freshly added
    song arrives with audio and no lyric. A missing .lrc is silent, not an
    error, which is why this fallback exists at all.
    """
    hashes = []
    for key in ('_qualitys', 'qualitys'):
        values = meta.get(key) or []
        for bucket in values.values() if isinstance(values, dict) else (values if isinstance(values, list) else []):
            if isinstance(bucket, dict) and bucket.get('hash'):
                hashes.append(bucket['hash'])
    if meta.get('hash'):
        hashes.append(meta['hash'])
    recording_hash = next((h for h in hashes if isinstance(h, str) and
                           re.fullmatch(r'[0-9a-fA-F]{32}', h)), None)
    params = {'ver': '1', 'man': 'yes', 'client': 'pc'}
    # A hash-only lookup identifies the recording independently of playlist
    # aliases. A combined keyword/hash search can fall back to keyword results.
    if recording_hash:
        params['hash'] = recording_hash
    else:
        params['keyword'] = ('%s %s' % (title, singer)).strip()
    try:
        search = 'https://lyrics.kugou.com/search?' + urllib.parse.urlencode(params)
        payload = json.load(urllib.request.urlopen(
            urllib.request.Request(search, headers={'User-Agent': UA}), timeout=20))
    except Exception:
        return None
    wanted = normalized(title)
    wanted_artists = artists(singer)
    if not wanted or not wanted_artists:
        return None
    candidates = payload.get('candidates') if isinstance(payload, dict) else None
    credited_artists = set()
    for credit in payload.get('artists', []) if isinstance(payload, dict) and isinstance(payload.get('artists'), list) else []:
        if isinstance(credit, dict) and isinstance(credit.get('base'), dict):
            name = credit['base'].get('author_name')
            if isinstance(name, str):
                credited_artists.update(artists(name))
    proposal = payload.get('proposal') if isinstance(payload, dict) else None
    # Only the service's preferred lyric may use recording identity to bridge
    # names; arbitrary alternatives still need the original exact checks.
    if recording_hash and proposal:
        candidates = sorted(candidates, key=lambda c: not (
            isinstance(c, dict) and str(c.get('id')) == str(proposal))) if isinstance(candidates, list) else []
    for candidate in candidates if isinstance(candidates, list) else []:
        if not isinstance(candidate, dict) or not all(isinstance(candidate.get(k), str) for k in ('song', 'singer')):
            continue
        same_title = normalized(candidate['song']) == wanted
        same_artist = bool(wanted_artists.intersection(artists(candidate['singer'])))
        # Kugou reports candidate duration in milliseconds. Keep live/remix
        # qualifiers in the title and reject recordings with different lengths.
        length = duration_seconds(candidate.get('duration', 0) / 1000) if isinstance(
            candidate.get('duration', 0), (int, float)) else 0
        if duration > 0 and length > 0 and abs(duration - length) > 8:
            continue
        hash_match = (recording_hash and proposal and str(candidate.get('id')) == str(proposal)
                      and duration > 0 and length > 0 and abs(duration - length) <= 2
                      and (same_artist or (same_title and wanted_artists.intersection(credited_artists))))
        if not (same_title and same_artist) and not hash_match:
            continue
        try:
            query = urllib.parse.urlencode({
                'ver': '1', 'client': 'pc', 'fmt': 'lrc', 'charset': 'utf8',
                'id': candidate['id'], 'accesskey': candidate['accesskey']})
            body = json.load(urllib.request.urlopen(
                urllib.request.Request('https://lyrics.kugou.com/download?' + query,
                                       headers={'User-Agent': UA}), timeout=20))
            text = base64.b64decode(body.get('content') or '').decode('utf-8', 'replace')
            if valid_lrc(text):
                return text.lstrip('\ufeff')
        except Exception:
            continue
    return None


def atomic_text(path, text):
    handle, temporary = tempfile.mkstemp(prefix='.lume-lyrics-', suffix='.tmp', dir=os.path.dirname(path))
    try:
        with os.fdopen(handle, 'w', encoding='utf-8', newline='\n') as stream:
            stream.write(text.rstrip('\n') + '\n')
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.remove(temporary)


def sync_lyrics(audio, cached, meta, title, singer, duration):
    base = os.path.splitext(audio)[0]
    path = base + '.lrc'
    try:
        with open(path, 'rb') as stream:
            content = stream.read(256 * 1024 + 1)
        present = False
        for encoding in ('utf-8-sig', 'utf-16', 'gb18030', 'big5'):
            try:
                present = valid_lrc(content.decode(encoding))
            except UnicodeError:
                continue
            if present:
                break
    except OSError:
        present = False
    main = cached.get('lyric')
    if not valid_lrc(main):
        main = re.sub(r'<\d+,\d+>', '', cached.get('lxlyric') or '')
    if not present and not valid_lrc(main):
        main = fetch_lyric(meta, title, singer, duration)
    if not present and not valid_lrc(main):
        return 'missing'
    try:
        if not present:
            atomic_text(path, main)
        # Standard LRC remains usable by other players; retain LX's originals
        # separately so Lume can read word timings, translation and romanization.
        for kind, suffix in (('lxlyric', '.lx.lrc'), ('tlyric', '.t.lrc'), ('rlyric', '.r.lrc')):
            text = cached.get(kind)
            if valid_lrc(text):
                target = base + suffix
                atomic_text(target, text)
        return 'present' if present else 'saved'
    except OSError:
        return 'failed'


def process(index, row, out_dir, lyrics, quality, want_lyric, want_cover, counters, base,
            lyrics_only=False):
    global done
    try:
        meta = json.loads(row['meta'] or '{}')
        if not isinstance(meta, dict):
            meta = {}
    except Exception:
        meta = {}
    src = row['source']
    title = row['name']
    singer = row['singer'] or ''
    audio = existing(os.path.join(out_dir, base))
    result = 'ok'

    if audio is None and lyrics_only:
        result = 'skip'
    elif audio is None:
        # The service answers only for some levels, so the levels are tried in
        # order of preference until one resolves. Trying a single level meant a
        # failed request per track whenever the preferred one was unsupported.
        levels = [quality] + [l for l in ('128k', '320k', 'flac') if l != quality]
        candidates = []
        for level in levels:
            if src == 'kg':
                ident = hash_of(meta, level)
            else:
                ident = meta.get('songId')
            if ident:
                candidates.append((level, ident))
        if not candidates:
            result = 'noid'
        else:
            url = None
            for level, ident in candidates:
                # The service throttles: a burst of requests starts answering
                # "None", and the same track resolves again a few seconds later.
                # So the wait grows with each attempt instead of being a flat
                # 1.5 s, which was short enough to burn all retries on a throttle.
                for attempt in range(3):
                    try:
                        url = resolve(src, ident, level)
                    except Exception:
                        url = None
                    if url and '/None' not in url:
                        break
                    time.sleep(2.0 + attempt * 3.0)
                # A short pause between tracks: the measured sweet spot is about
                # two seconds, and without it the failure rate nearly doubles.
                time.sleep(1.5)
                if url and '/None' not in url:
                    quality = level
                    break
                url = None
            if not url or '/None' in url:
                result = 'fail'
            else:
                audio = os.path.join(out_dir, base + ext_of(url))
                try:
                    download(url, audio)
                except Exception:
                    if os.path.exists(audio + '.part'):
                        try:
                            os.remove(audio + '.part')
                        except Exception:
                            pass
                    result = 'fail'
                # 解析站第一次请求常常给一段广告／试听。下完量一下时长，
                # 太短就丢掉重新解析 —— 用户那边也是再点一次才听到正片，
                # 这里相当于替他把「再点一次」做了，最多换三次。
                if result == 'ok':
                    for retry in range(3):
                        seconds = audio_seconds(audio)
                        if seconds <= 0 or seconds >= AD_SECONDS:
                            break
                        try:
                            os.remove(audio)
                        except Exception:
                            pass
                        time.sleep(2.0 + retry * 2.0)
                        fresh = None
                        try:
                            fresh = resolve(src, candidates[0][1], candidates[0][0])
                        except Exception:
                            fresh = None
                        if not fresh or '/None' in fresh:
                            result = 'fail'
                            break
                        audio = os.path.join(out_dir, base + ext_of(fresh))
                        try:
                            download(fresh, audio)
                        except Exception:
                            result = 'fail'
                            break
                    else:
                        # 三次都还是短片段：留不下正片，算失败，别把广告当歌存着。
                        if result == 'ok' and 0 < audio_seconds(audio) < AD_SECONDS:
                            try:
                                os.remove(audio)
                            except Exception:
                                pass
                            result = 'fail'
    else:
        result = 'skip'

    if result in ('ok', 'skip') and audio:
        if want_lyric:
            lyric_status = sync_lyrics(audio, lyrics.get((row['id'], src), {}), meta, title, singer,
                                       duration_seconds(row.get('interval')))
            with lock:
                key = 'lyrics_' + lyric_status
                counters[key] = counters.get(key, 0) + 1
                if lyric_status in ('missing', 'failed'):
                    failed_titles.append({'title': re.sub(r'[\x00-\x1f\x7f]', ' ', '%s - %s' % (title, singer))[:64],
                                          'reason': 'lyric-' + lyric_status})
        # A track that is already downloaded may still be missing its picture,
        # so the cover is repaired for skipped rows too.
        if want_cover:
            sync_cover(audio, meta)

    with lock:
        if want_lyric and (not audio or result not in ('ok', 'skip')):
            counters['lyrics_skipped'] = counters.get('lyrics_skipped', 0) + 1
        done += 1
        counters[result] = counters.get(result, 0) + 1
        # 失败的行记下名字，便于知道是哪几首歌取不到地址。
        if result in ('fail', 'noid'):
            failed_titles.append({'title': re.sub(r'[\x00-\x1f\x7f]', ' ', '%s - %s' % (title or '', singer or ''))[:64],
                                  'reason': 'audio-failed'})
        progress('lyrics' if lyrics_only else 'download')
    return result


def main():
    try:
        sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    except Exception:
        pass

    import argparse
    ap = argparse.ArgumentParser()
    ap.add_argument('--list', default=DEFAULT_LIST,
                    help='LX Music 里的歌单 ID；留空则读配置文件里的 list')
    ap.add_argument('--out', default='')
    ap.add_argument('--db', default='', help='LX lx.data.db 的路径（支持便携版）')
    ap.add_argument('--config', default='', help='可选配置文件，缺省读取程序旁的配置')
    # 128k is the level the resolution service actually answers with; a higher
    # one fails for every track, which used to cost a wasted request each.
    ap.add_argument('--quality', default='128k')
    ap.add_argument('--no-lyric', action='store_true')
    ap.add_argument('--lyrics-only', action='store_true',
                    help='只补齐已有音频的歌词，不下载、转码或改动音频，不要求解析服务')
    ap.add_argument('--no-cover', action='store_true')
    ap.add_argument('--no-convert', action='store_true')
    ap.add_argument('--resolver', default='',
                    help='解析站模板，含 {src} {id} {level}；留空则用配置文件里的')
    # 列出 LX 里的歌单，供界面选择。此时不做任何下载，也不要求配好解析站。
    ap.add_argument('--list-playlists', action='store_true',
                    help='只列出 LX 里的歌单（JSON），不下载')
    args = ap.parse_args()
    config = load_config(args.config or None)
    args.db = args.db or config.get('db') or ''

    if args.list_playlists:
        try:
            conn = open_db(args.db)
        except Exception as error:
            emit('LVLISTS', {'error': str(error) if isinstance(error, RuntimeError) else 'invalid-lx-db', 'lists': []})
            return 1
        try:
            rows = list_playlists(conn)
        except Exception as error:
            emit('LVLISTS', {'error': str(error) if isinstance(error, RuntimeError) else 'invalid-lx-db', 'lists': []})
            return 1
        finally:
            conn.close()
        emit('LVLISTS', {'lists': [
            {'id': r['id'], 'name': r['name'], 'songs': r['songs']} for r in rows]})
        return 0

    global total, done, RESOLVER
    done = 0
    failed_titles.clear()
    # The resolution service is not an official channel: it can change or vanish,
    # so it is read from the command line or the config file rather than baked in.
    RESOLVER = (args.resolver or config.get('resolver') or '').strip()
    if not args.lyrics_only and not RESOLVER:
        emit('LVEND', {'ok': 0, 'fail': 0, 'skip': 0, 'converted': 0, 'total': 0,
                       'error': 'no-resolver'})
        return 1
    if not args.lyrics_only and '{id}' not in RESOLVER:
        emit('LVEND', {'ok': 0, 'fail': 0, 'skip': 0, 'converted': 0, 'total': 0,
                       'error': 'no-resolver'})
        return 1
    # 歌单和输出目录也允许由配置文件补足，命令行优先。
    if not args.list:
        args.list = config.get('list') or ''
    if not args.out:
        args.out = config.get('out') or DEFAULT_OUT
    counters = {}
    try:
        conn = open_db(args.db)
        if not args.list:
            # Nothing configured: use the user's own playlist instead of asking
            # for a database id a normal person has no way to find. Reported
            # through the progress stream so the UI can say which one it took.
            found = discover_list(conn)
            if not found:
                conn.close()
                emit('LVEND', {'ok': 0, 'fail': 0, 'skip': 0, 'converted': 0, 'total': 0,
                               'error': 'no-playlist'})
                return 1
            args.list, picked_name, picked_songs = found
            emit('LVP', {'stage': 'resolve', 'list': args.list,
                         'name': picked_name, 'songs': picked_songs})
        rows = [dict(r) for r in conn.execute(
            'select id,listId,name,singer,source,interval,meta from my_list_music_info where listId=? order by rowid',
            (args.list,))]
        lyrics = {}
        if not args.no_lyric:
            for r in conn.execute('select id,source,type,text from lyric'):
                if not r['text']:
                    continue
                try:
                    lyrics.setdefault((r['id'], r['source']), {})[r['type']] = base64.b64decode(r['text']).decode('utf-8', 'replace')
                except Exception:
                    pass
        conn.close()
    except Exception as error:
        emit('LVEND', {'ok': 0, 'fail': 0, 'skip': 0, 'converted': 0, 'total': 0, 'error': str(error) if isinstance(error, RuntimeError) else 'invalid-lx-db'})
        return 1

    # Repeated entries of the same recording must not race over the same file.
    rows = list({track_key(row): row for row in rows}.values())
    total = len(rows)
    if not total:
        emit('LVEND', {'ok': 0, 'fail': 0, 'skip': 0, 'converted': 0, 'total': 0,
                       'error': 'no-playlist'})
        return 1

    try:
        os.makedirs(args.out, exist_ok=True)
    except Exception as error:
        emit('LVEND', {'ok': 0, 'fail': 0, 'skip': 0, 'converted': 0, 'total': 0,
                       'error': 'output-unavailable'})
        return 1

    try:
        names = plan_names(rows, args.out, remember=not args.lyrics_only)
    except (OSError, ValueError) as error:
        emit('LVEND', {'error': 'audio-name-conflict' if str(error) == 'audio-name-conflict'
                       else 'invalid-audio-index', 'total': total})
        return 1
    progress('lyrics' if args.lyrics_only else 'download')
    with concurrent.futures.ThreadPoolExecutor(WORKERS) as pool:
        list(pool.map(lambda pair: process(pair[0], pair[1], args.out, lyrics, args.quality,
                                           not args.no_lyric, not args.no_cover, counters,
                                           names[pair[0]], args.lyrics_only),
                      enumerate(rows)))

    converted = 0
    if not args.no_convert and not args.lyrics_only:
        pending = [os.path.join(args.out, name) for name in sorted(os.listdir(args.out))
                   if os.path.splitext(name)[1].lower() in CONVERT_EXT]
        for index, path in enumerate(pending):
            if convert(path):
                converted += 1
            emit('LVP', {'stage': 'convert', 'done': index + 1, 'total': len(pending)})

    emit('LVEND', {'details': failed_titles[:20],
                   'lyrics': {key: counters.get('lyrics_' + key, 0)
                              for key in ('saved', 'present', 'missing', 'failed', 'skipped')},
                   'ok': counters.get('ok', 0), 'fail': counters.get('fail', 0),
                   'skip': counters.get('skip', 0), 'noid': counters.get('noid', 0),
                   'converted': converted, 'total': total})
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception as error:
        emit('LVEND', {'ok': 0, 'fail': 0, 'skip': 0, 'converted': 0, 'total': 0, 'error': str(error)})
        sys.exit(1)
