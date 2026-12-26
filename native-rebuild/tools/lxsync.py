# -*- coding: utf-8 -*-
"""
Lume -> LX Music 一键同步（由 Lume 原生侧调用，不面向用户直接运行）

做的事：
  1. 读 LX 的 lx.data.db，取出指定歌单
  2. 逐首从解析站拿真实地址并下载（已存在的跳过）
  3. 写同名 .lrc
  4. 缺少内嵌封面时补齐同名 .cover.jpg / .cover.png，不改写音频
  5. 仅发布通过校验的原始音频，不转码或替换已有文件

进度通过 stdout 逐行输出，供 Lume 读取：
  LVP  {"stage":"download","done":3,"total":99}
  LVEND {"ok":99,"fail":0,"skip":0,"converted":0,"total":99}
  失败时：LVEND {"ok":0,"fail":0,"skip":0,"converted":0,"total":0,"error":"..."}
"""
import base64
import concurrent.futures
import hashlib
import http.client
import math
import shutil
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
# Keep resolver requests serial. A separate bounded worker handles sidecars.
LEVELS = {'auto': ('320k', '128k'), '128k': ('128k',), '320k': ('320k',), 'flac': ('flac',)}
MAX_AUDIO_BYTES = 512 * 1024 * 1024
BUNDLED_PROBE = Path(__file__).resolve().parent / 'python-runtime' / 'ffprobe.exe'
PROBE = str(BUNDLED_PROBE) if BUNDLED_PROBE.is_file() else shutil.which('ffprobe')
last_progress = 0.0
last_resolution = 0.0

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
    global last_progress
    now = time.monotonic()
    if done != total and now - last_progress < 0.25 and not extra:
        return
    last_progress = now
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
        with opener.open(req, timeout=15) as response:
            return response.headers.get('Location')
    except urllib.error.HTTPError as e:
        with e:
            return e.headers.get('Location') if 300 <= e.code < 400 else None


class AudioProblem(Exception):
    """Only a bounded reason code crosses the helper/UI boundary."""


def download(url, dest):
    if urllib.parse.urlsplit(url).scheme not in ('http', 'https'):
        raise AudioProblem('audio-resolve')
    headers = {'User-Agent': UA, 'Accept-Encoding': 'identity'}
    received, total_bytes, tag = 0, -1, ''
    for attempt in range(2):
        if attempt:
            # Only append when the server proves this is the same byte stream.
            headers.update({'Range': 'bytes=%d-' % received, 'If-Range': tag})
        req = urllib.request.Request(url, headers=headers)
        with urllib.request.urlopen(req, timeout=45) as response:
            length = int(response.headers.get('Content-Length', '-1'))
            if length > MAX_AUDIO_BYTES or response.headers.get_content_maintype() == 'text':
                raise AudioProblem('audio-invalid')
            if response.status == 200:
                received, total_bytes = 0, length
                tag = response.headers.get('ETag', '')
            elif attempt and response.status == 206:
                expected = 'bytes %d-%d/%d' % (received, total_bytes - 1, total_bytes)
                if response.headers.get('Content-Range') != expected or response.headers.get('ETag') != tag:
                    raise AudioProblem('audio-invalid')
            else:
                raise AudioProblem('audio-invalid')
            with open(dest, 'ab' if received else 'wb') as stream:
                while True:
                    try:
                        chunk = response.read(128 * 1024)
                    except (http.client.HTTPException, OSError):
                        if total_bytes < 0:
                            raise AudioProblem('audio-failed')
                        break
                    if not chunk:
                        break
                    received += len(chunk)
                    if received > MAX_AUDIO_BYTES or (total_bytes >= 0 and received > total_bytes):
                        raise AudioProblem('audio-invalid')
                    stream.write(chunk)
        if received and (total_bytes < 0 or received == total_bytes):
            return
        if not received or not tag.startswith('"') or not tag.endswith('"'):
            break
    raise AudioProblem('audio-invalid')


def probe_audio(path, expected, quality):
    # Inspect local audio containers only. Never follow a playlist or trust a URL suffix.
    if not PROBE:
        raise AudioProblem('missing-ffprobe')
    cmd = [PROBE, '-v', 'error', '-protocol_whitelist', 'file',
           '-format_whitelist', 'mp3,flac,aac,ogg,mov,mp4,m4a,3gp,3g2,mj2',
           '-select_streams', 'a:0', '-count_packets', '-show_entries',
           'stream=codec_name,bit_rate,duration,nb_read_packets:format=format_name,duration',
           '-of', 'json', path]
    try:
        proc = subprocess.run(cmd, capture_output=True, timeout=60,
                              creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        if proc.returncode or proc.stderr.strip():
            raise AudioProblem('audio-invalid')
        info = json.loads(proc.stdout)
        stream = info['streams'][0]
        codec = stream['codec_name']
        container = info['format']['format_name'].split(',')[0]
        extension = {('mp3','mp3'):'.mp3', ('flac','flac'):'.flac', ('ogg','vorbis'):'.ogg',
                     ('ogg','opus'):'.ogg', ('mov','aac'):'.m4a', ('mov','alac'):'.m4a',
                     ('aac','aac'):'.aac'}.get((container, codec))
        if not extension or int(stream['nb_read_packets']) < 1:
            raise AudioProblem('audio-invalid')
        seconds = float(stream.get('duration') or info['format'].get('duration') or 0)
        if not math.isfinite(seconds) or seconds <= 0:
            raise AudioProblem('audio-invalid')
        if expected > 0:
            if abs(seconds - expected) > max(1, min(12, expected * .035)):
                raise AudioProblem('audio-duration')
        elif seconds < 45:
            raise AudioProblem('audio-duration')
        # Container bit rates can include a large cover; only use the audio stream.
        kbps = round(float(stream.get('bit_rate') or 0) / 1000)
        if not 0 <= kbps <= 100000:
            raise AudioProblem('audio-invalid')
        if quality == 'flac' and codec != 'flac':
            raise AudioProblem('audio-quality')
        if codec not in ('flac','alac') and kbps < {'320k':300,'128k':120}.get(quality, 0):
            raise AudioProblem('audio-quality')
        return extension, codec.upper(), kbps, seconds
    except (FileNotFoundError, PermissionError):
        raise AudioProblem('missing-ffprobe')
    except (ValueError, KeyError, TypeError, IndexError, OverflowError, subprocess.SubprocessError):
        raise AudioProblem('audio-invalid')


def acquire_audio(base, src, ident, level, quality, expected):
    global last_resolution
    # Resolve again after a failed transfer so a short-lived URL is not reused.
    gap = 1.5 - (time.monotonic() - last_resolution)
    if gap > 0:
        time.sleep(gap)
    try:
        url = resolve(src, ident, level)
    except (OSError, ValueError, KeyError, http.client.HTTPException):
        raise AudioProblem('audio-resolve')
    finally:
        last_resolution = time.monotonic()
    if not url or '/None' in url:
        raise AudioProblem('audio-resolve')
    fd, temporary = tempfile.mkstemp(prefix='.lume-audio-', suffix='.part', dir=os.path.dirname(base))
    os.close(fd)
    try:
        try:
            download(url, temporary)
        except (urllib.error.URLError, http.client.HTTPException, TimeoutError, ConnectionError, ValueError):
            raise AudioProblem('audio-failed')
        extension, codec, kbps, _ = probe_audio(temporary, expected, quality)
        dest = base + extension
        # A simultaneous import must never be overwritten, even on a retry.
        if existing(base):
            raise FileExistsError(dest)
        if os.name == 'nt':
            os.rename(temporary, dest)  # Windows rename refuses an existing target.
        else:
            os.link(temporary, dest)
        return dest, codec, kbps
    finally:
        try:
            os.unlink(temporary)
        except OSError:
            pass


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


def hash_of(meta, quality):
    for group in ('_qualitys', 'qualitys'):
        values = meta.get(group)
        if isinstance(values, dict):
            item = values.get(quality)
            if isinstance(item, dict) and item.get('hash'):
                return item['hash']
        elif isinstance(values, list):
            for item in values:
                if isinstance(item, dict) and item.get('type') == quality and item.get('hash'):
                    return item['hash']
    # Older LX records may only carry one identifier, without a tier label.
    return meta.get('hash')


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


def library_key(value):
    value = normalized(value)
    if os.name != 'nt' or not value or value.isascii():
        return value
    # The native library uses the same Windows simplified Chinese mapping.
    import ctypes
    result = ctypes.create_unicode_buffer(len(value) * 2 + 1)
    if ctypes.windll.kernel32.LCMapStringW(0x0804, 0x02000000, value, -1, result, len(result)):
        return result.value
    return value


def library_index(path):
    """Read Lume's local snapshot only. Never scan or write to other directories."""
    index = {}
    if not path:
        return index
    try:
        with open(path, 'rb') as stream:
            data = stream.read(32 * 1024 * 1024 + 1)
        if len(data) > 32 * 1024 * 1024:
            return index
        snapshot = json.loads(data)
        if not isinstance(snapshot, dict) or snapshot.get('version') != 1:
            return index
        for track in snapshot.get('tracks', [])[:4096]:
            if not isinstance(track, dict) or not track.get('artist') or not track.get('title'):
                continue
            key = library_key(track['title']), library_key(track['artist'])
            if all(key):
                index.setdefault(key, []).append(track)
    except (OSError, TypeError, ValueError, ImportError):
        return {}
    return index


def already_in_library(index, title, singer, duration, meta):
    if not index or not title or not singer or not duration:
        return False
    album = library_key(meta.get('albumName'))
    for track in index.get((library_key(title), library_key(singer)), ()):
        try:
            if abs(float(track['duration']) - duration) > 1:
                continue
            other = library_key(track.get('album'))
            if album and other and album != other:
                continue
            if bool(re.search('现场|演唱会|翻唱|伴奏|live|remix|cover|acoustic', album)) != bool(
                    re.search('现场|演唱会|翻唱|伴奏|live|remix|cover|acoustic', other)):
                continue
            path = Path(track['source'])
            if not path.is_absolute() or path.drive.startswith('\\\\') or path.suffix.lower() not in AUDIO_EXT + ('.wav','.wma'):
                continue
            stat = path.stat()
            if stat.st_size != track['bytes'] or not path.is_file():
                continue
            if os.name == 'nt' and stat.st_mtime_ns // 100 + 116444736000000000 != track['modified']:
                continue
            return True
        except (OSError, KeyError, TypeError, ValueError):
            continue
    return False


def artists(value):
    return {normalized(part) for part in re.split(r'[/&,，、;；]', value or '') if normalized(part)}


def duration_seconds(value):
    try:
        if isinstance(value, str) and ':' in value:
            parts = value.split(':')
            if len(parts) not in (2, 3):
                return 0
            seconds = sum(float(part) * 60 ** i for i, part in enumerate(reversed(parts)))
        else:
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


def fetch_audio(base, src, meta, quality, expected, title):
    if not PROBE:
        raise AudioProblem('missing-ffprobe')
    failure = 'audio-noid'
    for level in LEVELS[quality]:
        ident = hash_of(meta, level) if src == 'kg' else meta.get('songId')
        if not ident:
            continue
        for attempt in range(2):
            if attempt:
                time.sleep(2)
            with lock:
                progress('download', {'activity': ('重试 ' if attempt else '') + level + ' · ' + title})
            try:
                return acquire_audio(base, src, ident, level, quality, expected)
            except AudioProblem as error:
                reason = str(error)
                if failure == 'audio-noid' or reason != 'audio-resolve':
                    failure = reason
                if reason in ('audio-quality', 'missing-ffprobe'):
                    break
    raise AudioProblem(failure)


def process(index, row, out_dir, lyrics, quality, want_lyric, want_cover, counters, base,
            lyrics_only=False, sidecars=None, library=None):
    try:
        meta = json.loads(row['meta'] or '{}')
        if not isinstance(meta, dict):
            meta = {}
    except (ValueError, TypeError):
        meta = {}
    src, title, singer = row['source'], row['name'] or '', row['singer'] or ''
    label = re.sub(r'[\x00-\x1f\x7f]', ' ', ' - '.join(filter(None, (title, singer))))[:64]
    expected = duration_seconds(row.get('interval'))
    stem = os.path.join(out_dir, base)
    audio = existing(stem)
    result, reason, measured = 'skip', '', ''
    # A match outside the target counts as a skip, never as permission to
    # update its tags, sidecar lyrics, or cover.
    known = not audio and not lyrics_only and already_in_library(library, title, singer, expected, meta)
    if not audio and not lyrics_only and not known:
        try:
            audio, codec, kbps = fetch_audio(stem, src, meta, quality, expected, label)
            result = 'ok'
            measured = codec + (' %d kbps' % kbps if kbps else '')
            stats = counters.setdefault('quality', {}).setdefault(
                codec, {'format': codec, 'count': 0, 'low': kbps, 'high': kbps})
            stats['count'] += 1
            stats['low'] = min(stats['low'], kbps)
            stats['high'] = max(stats['high'], kbps)
        except AudioProblem as error:
            reason = str(error)
            result = 'noid' if reason == 'audio-noid' else 'fail'
        except OSError:
            reason, result = 'audio-write', 'fail'

    def finish():
        global done
        status = 'skipped'
        if audio and want_lyric:
            try:
                status = sync_lyrics(audio, lyrics.get((row['id'], src), {}), meta, title, singer, expected)
            except (ValueError, TypeError, OSError, AttributeError):
                status = 'failed'
        if audio and want_cover:
            try:
                sync_cover(audio, meta)
            except (ValueError, TypeError, OSError, AttributeError):
                pass  # An optional cover cannot invalidate an already verified file.
        with lock:
            if known:
                counters['inLibrary'] = counters.get('inLibrary', 0) + 1
            if want_lyric and not known:
                key = 'lyrics_' + status
                counters[key] = counters.get(key, 0) + 1
            issue = reason or ('lyric-' + status if status in ('missing','failed') else '')
            if issue and len(failed_titles) < 20:
                failed_titles.append({'title': label, 'reason': issue})
            done += 1
            counters[result] = counters.get(result, 0) + 1
            progress('lyrics' if lyrics_only else 'download',
                     {'activity': measured + ' · ' + label} if measured else None)
        return result

    if sidecars is not None:
        return sidecars.submit(finish)
    return finish()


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
    ap.add_argument('--library', default='', help=argparse.SUPPRESS)
    ap.add_argument('--db', default='', help='LX lx.data.db 的路径（支持便携版）')
    ap.add_argument('--config', default='', help='可选配置文件，缺省读取程序旁的配置')
    ap.add_argument('--quality', choices=tuple(LEVELS), default='auto')
    ap.add_argument('--no-lyric', action='store_true')
    ap.add_argument('--lyrics-only', action='store_true',
                    help='只补齐已有音频的歌词，不下载、转码或改动音频，不要求解析服务')
    ap.add_argument('--no-cover', action='store_true')
    ap.add_argument('--no-convert', action='store_true', help=argparse.SUPPRESS)  # legacy, now always true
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

    global total, done, RESOLVER, last_progress, last_resolution
    last_progress = last_resolution = 0.0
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
            for r in conn.execute('''select l.id,l.source,l.type,l.text from lyric l
                    join (select distinct id,source from my_list_music_info where listId=?) m
                    on l.id=m.id and l.source=m.source''', (args.list,)):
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
    # The resolver and file transfers stay serial. At most one completed track
    # can wait behind an in-flight lyric/cover job. Drain before publishing LVEND.
    library = library_index(args.library) if not args.lyrics_only else {}
    pending = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=1) as sidecars:
        for index, row in enumerate(rows):
            if len(pending) == 2:
                pending.pop(0).result()
            pending.append(process(index, row, args.out, lyrics, args.quality, not args.no_lyric,
                                   not args.no_cover, counters, names[index], args.lyrics_only, sidecars, library))
        for future in pending:
            future.result()

    emit('LVEND', {'details': failed_titles[:20],
                   'stage': 'lyrics' if args.lyrics_only else 'download',
                   'quality': list(counters.get('quality', {}).values()),
                   'inLibrary': counters.get('inLibrary', 0),
                   'lyrics': {key: counters.get('lyrics_' + key, 0)
                              for key in ('saved', 'present', 'missing', 'failed', 'skipped')},
                   'ok': counters.get('ok', 0), 'fail': counters.get('fail', 0),
                   'skip': counters.get('skip', 0), 'noid': counters.get('noid', 0),
                   'converted': 0, 'total': total})
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except Exception:
        emit('LVEND', {'ok': 0, 'fail': 0, 'skip': 0, 'converted': 0, 'total': 0, 'error': 'sync-failed'})
        sys.exit(1)
