"""Offline LX sync regressions; never reads the user's database or downloads audio."""
import base64
import importlib.util
import io
import json
import os
import subprocess
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('lxsync', Path(__file__).parents[2] / 'tools/lxsync.py')
lx = importlib.util.module_from_spec(spec)
spec.loader.exec_module(lx)


class LyricsSyncTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix='lume-lx-test-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.audio = self.root / 'Song - Singer.mp3'
        self.audio.write_bytes(b'audio unchanged')
        self.lrc = self.audio.with_suffix('.lrc')
        lx.done = lx.total = 0
        lx.failed_titles.clear()
        self.network = patch.object(lx.urllib.request, 'urlopen', side_effect=AssertionError('unexpected network'))
        self.network.start()
        self.addCleanup(self.network.stop)

    def lookup(self, candidates, text='[01:01.20]words\n'):
        calls = []
        def respond(request, **kwargs):
            calls.append(request.full_url)
            payload = {'candidates': candidates} if len(calls) == 1 else {
                'content': base64.b64encode(text.encode()).decode()}
            return io.BytesIO(json.dumps(payload).encode())
        with patch.object(lx.urllib.request, 'urlopen', side_effect=respond):
            result = lx.fetch_lyric({}, 'Song', 'Singer', 180)
        return result, calls

    def test_rejects_cover_live_and_wrong_duration(self):
        for changes in ({'singer': 'Cover Singer'}, {'song': 'Song (Live)'}, {'duration': 220000}):
            candidate = dict(song='Song', singer='Singer', duration=180000, id='1', accesskey='key')
            candidate.update(changes)
            result, calls = self.lookup([candidate])
            self.assertIsNone(result)
            self.assertEqual(len(calls), 1)

    def test_accepts_matching_recording_with_first_line_after_minute(self):
        result, calls = self.lookup([dict(song='Song', singer='Singer', duration=182000, id='1', accesskey='key')])
        self.assertIn('[01:01.20]', result)
        self.assertEqual(len(calls), 2)

    def hash_lookup(self, title, singer, candidate, credits=(), meta=None, proposal='1', duration=180):
        calls = []
        def respond(request, **kwargs):
            calls.append(request.full_url)
            query = lx.urllib.parse.urlparse(request.full_url)
            payload = (dict(candidates=[candidate], proposal=proposal,
                            artists=[{'base': {'author_name': name}} for name in credits])
                       if query.path == '/search' else
                       {'content': base64.b64encode(b'[00:01]fixture words').decode()})
            return io.BytesIO(json.dumps(payload).encode())
        with patch.object(lx.urllib.request, 'urlopen', side_effect=respond):
            result = lx.fetch_lyric({'hash': 'A' * 32} if meta is None else meta, title, singer, duration)
        return result, calls

    def test_hash_proposal_handles_artist_alias_live_omission_and_translated_title(self):
        for title, singer, song, artist, credits in [
                ("I don't wanna see u anymore", '乃万NINEONE', "I don't wanna see u anymore", 'NINEONE', ['乃万NINEONE']),
                ('我只能离开 (Live)', '颜人中', '我只能离开', '颜人中', []),
                ('看着你', 'Darren Hayes', "Creepin' up on You", 'Darren Hayes', [])]:
            with self.subTest(title=title):
                candidate = dict(song=song, singer=artist, duration=180700, id='1', accesskey='key')
                result, calls = self.hash_lookup(title, singer, candidate, credits)
                self.assertIn('fixture words', result)
                query = lx.urllib.parse.parse_qs(lx.urllib.parse.urlparse(calls[0]).query)
                self.assertEqual(query['hash'], ['A' * 32])
                self.assertNotIn('keyword', query, 'identity must not come from a keyword fallback')

    def test_relaxed_names_require_hash_proposal_duration_and_artist_evidence(self):
        candidate = dict(song='Song', singer='Alias', duration=180700, id='1', accesskey='key')
        for options in [dict(meta={}), dict(meta={'hash': 'not-a-hash'}), dict(proposal='other'),
                        dict(proposal=None), dict(duration=0), dict(credits=[]),
                        dict(candidate={**candidate, 'duration': 0}),
                        dict(candidate={**candidate, 'duration': 184000}),
                        dict(candidate={**candidate, 'song': 'Different Song'})]:
            with self.subTest(options=options):
                arguments = dict(title='Song', singer='Singer', candidate=candidate, credits=['Singer'])
                arguments.update(options)
                result, calls = self.hash_lookup(**arguments)
                self.assertIsNone(result)
                self.assertEqual(len(calls), 1)

    def test_keyword_proposal_cannot_relax_live_or_translated_title(self):
        for song in ('Song (Live)', 'Translated Title'):
            candidate = dict(song=song, singer='Singer', duration=180000, id='1', accesskey='key')
            result, calls = self.hash_lookup('Song', 'Singer', candidate, meta={})
            self.assertIsNone(result)
            self.assertEqual(len(calls), 1)

    def test_bad_hash_lyric_payload_falls_through_to_exact_candidate(self):
        responses = [dict(proposal='preferred', candidates=[
            dict(song='Song', singer='Singer', duration=180000, id='exact', accesskey='key'),
            dict(song='Translation', singer='Singer', duration=180000, id='preferred', accesskey='key')]),
            {'content': base64.b64encode(b'not timed lyrics').decode()},
            {'content': base64.b64encode(b'[00:01]valid fallback').decode()}]
        calls = []
        def respond(request, **kwargs):
            calls.append(request.full_url)
            return io.BytesIO(json.dumps(responses[len(calls)-1]).encode())
        with patch.object(lx.urllib.request, 'urlopen', side_effect=respond):
            result = lx.fetch_lyric({'hash': 'A'*32}, 'Song', 'Singer', 180)
        self.assertIn('valid fallback', result)
        self.assertIn('id=preferred', calls[1])
        self.assertIn('id=exact', calls[2])

    def test_repairs_empty_and_invalid_lrc(self):
        for text in ('', 'not timed', '[00:00.00]'):
            self.lrc.write_text(text)
            with patch.object(lx, 'fetch_lyric', return_value='[00:01]repaired'):
                self.assertEqual(lx.sync_lyrics(str(self.audio), {}, {}, 'Song', 'Singer', 180), 'saved')
            self.assertIn('repaired', self.lrc.read_text())
        self.assertEqual(self.audio.read_bytes(), b'audio unchanged')

    def test_preserves_valid_user_lyrics_and_common_encodings(self):
        for encoding in ('utf-8', 'utf-16', 'gb18030'):
            content = '[00:01]自己的歌词'.encode(encoding)
            self.lrc.write_bytes(content)
            self.assertEqual(lx.sync_lyrics(str(self.audio), {'lyric': '[00:01]other'}, {}, 'Song', 'Singer', 180), 'present')
            self.assertEqual(self.lrc.read_bytes(), content)

    def test_preserves_word_translation_romanization_sidecars(self):
        cached = {'lyric': '[00:01]hello', 'lxlyric': '[00:01]<0,500>hel<500,500>lo',
                  'tlyric': '[00:01]你好', 'rlyric': '[00:01]ni hao'}
        self.assertEqual(lx.sync_lyrics(str(self.audio), cached, {}, 'Song', 'Singer', 180), 'saved')
        for kind, ext in [('lxlyric', '.lx.lrc'), ('tlyric', '.t.lrc'), ('rlyric', '.r.lrc')]:
            self.assertEqual(self.audio.with_suffix(ext).read_text(encoding='utf8').strip(), cached[kind])

    def test_can_derive_plain_lrc_from_word_cache(self):
        self.assertEqual(lx.sync_lyrics(str(self.audio), {'lxlyric': '[00:01]<0,500>hello'}, {}, 'Song', 'Singer', 180), 'saved')
        self.assertEqual(self.lrc.read_text().strip(), '[00:01]hello')

    def test_missing_and_write_failure_have_distinct_results(self):
        with patch.object(lx, 'fetch_lyric', return_value=None):
            self.assertEqual(lx.sync_lyrics(str(self.audio), {}, {}, 'Song', 'Singer', 180), 'missing')
        with patch.object(lx, 'atomic_text', side_effect=PermissionError('fixture')):
            self.assertEqual(lx.sync_lyrics(str(self.audio), {'lyric': '[00:01]hello'}, {}, 'Song', 'Singer', 180), 'failed')

    def test_atomic_replace_failure_preserves_original_and_cleans_temporary(self):
        self.lrc.write_bytes(b'original')
        with patch.object(lx.os, 'replace', side_effect=PermissionError('fixture')):
            with self.assertRaises(PermissionError):
                lx.atomic_text(str(self.lrc), '[00:01]new')
        self.assertEqual(self.lrc.read_bytes(), b'original')
        self.assertEqual(list(self.root.glob('.lume-lyrics-*')), [])

    def test_lyrics_only_main_uses_source_cache_without_resolver_or_audio_changes(self):
        db = self.root / 'lx.db'
        with sqlite3.connect(db) as conn:
            conn.executescript('CREATE TABLE my_list_music_info(id TEXT,listId TEXT,name TEXT,singer TEXT,source TEXT,interval TEXT,meta TEXT);'
                               'CREATE TABLE lyric(id TEXT,source TEXT,type TEXT,text TEXT);')
            conn.executemany('INSERT INTO my_list_music_info VALUES(?,?,?,?,?,?,?)', [
                ('1','list','Song','Singer','kg','03:00','{}'),
                ('1','list','Song','Singer','kg','03:00','{}'),
                ('2','list','Missing','Singer','kg','03:00','{}')])
            for source, text in [('qq','[00:01]wrong source'),('kg','[00:01]right source')]:
                conn.execute('INSERT INTO lyric VALUES(?,?,?,?)',('1',source,'lyric',base64.b64encode(text.encode()).decode()))
        conn.close()
        output = []
        with patch.object(lx, 'db_path', return_value=str(db)), patch.object(lx, 'load_config', return_value={}), \
             patch.object(lx, 'emit', side_effect=lambda prefix, value: output.append((prefix, value))), \
             patch.object(sys, 'argv', ['lxsync', '--lyrics-only', '--list', 'list', '--out', str(self.root)]), \
             patch.object(lx, 'resolve', side_effect=AssertionError('audio resolution forbidden')), \
             patch.object(lx, 'convert', side_effect=AssertionError('audio conversion forbidden')):
            self.assertEqual(lx.main(), 0)
        result = output[-1][1]
        self.assertEqual(result['total'], 2, 'repeated playlist rows count once')
        self.assertEqual(result['lyrics'], dict(saved=1,present=0,missing=0,failed=0,skipped=1))
        self.assertIn('right source', self.lrc.read_text())
        self.assertEqual(self.audio.read_bytes(), b'audio unchanged')
        self.assertFalse((self.root / 'Missing - Singer.mp3').exists())

    def test_portable_cli_default_playlist_and_unicode_database_path(self):
        db = self.root / 'LX 中文 # portable.db'
        conn = sqlite3.connect(db)
        conn.executescript('CREATE TABLE my_list(id TEXT,name TEXT);'
            'CREATE TABLE my_list_music_info(id TEXT,listId TEXT,name TEXT,singer TEXT,source TEXT,interval TEXT,meta TEXT);'
            'CREATE TABLE lyric(id TEXT,source TEXT,type TEXT,text TEXT);')
        conn.execute('INSERT INTO my_list_music_info VALUES(?,?,?,?,?,?,?)',('1','default','Song','Singer','kg','03:00','{}'))
        conn.execute('INSERT INTO lyric VALUES(?,?,?,?)',('1','kg','lyric',base64.b64encode(b'[00:01]cached').decode()))
        conn.commit();conn.close()
        environment={**os.environ,'PATH':'','APPDATA':str(self.root / 'empty profile')}
        helper=os.environ.get('LUME_LX_SYNC_HELPER',lx.__file__)
        config=self.root / 'isolated-config.json'
        config.write_text('{}',encoding='utf8')
        command=[sys.executable,'-I','-B',helper,'--config',str(config),'--db',str(db),'--out',str(self.root)]
        listed=subprocess.run(command+['--list-playlists'],capture_output=True,encoding='utf8',env=environment,timeout=15)
        self.assertEqual(listed.returncode,0,listed.stderr+listed.stdout)
        self.assertEqual(json.loads(listed.stdout.split('LVLISTS ',1)[1])['lists'][0]['id'],'default')
        synced=subprocess.run(command+['--lyrics-only'],capture_output=True,encoding='utf8',env=environment,timeout=15)
        self.assertEqual(synced.returncode,0,synced.stderr+synced.stdout)
        result=json.loads(synced.stdout.rsplit('LVEND ',1)[1])
        self.assertEqual(result['lyrics']['saved'],1)
        self.assertEqual(self.lrc.read_text().strip(),'[00:01]cached')
        self.assertEqual(self.audio.read_bytes(),b'audio unchanged')

    def test_malformed_online_responses_are_missing_lyrics(self):
        for payload in (None,[],{'candidates':'bad'},{'candidates':[None,{'song':None,'singer':[]}]}):
            with patch.object(lx.urllib.request,'urlopen',return_value=io.BytesIO(json.dumps(payload).encode())):
                self.assertIsNone(lx.fetch_lyric({'qualitys':42},'Song','Singer',180))

    def row(self, ident='1', album='Album'):
        return dict(id=ident, name='Song', singer='Singer', source='kg', interval='03:00',
                    meta=json.dumps(dict(songId=ident, albumName=album)))

    def test_cover_sync_writes_sidecar_once_and_never_rewrites_audio(self):
        png = b'\x89PNG\r\n\x1a\nfixture'
        meta = {'picUrl':'https://example.invalid/cover.png'}
        with patch.object(lx.urllib.request, 'urlopen', return_value=io.BytesIO(png)) as request:
            self.assertEqual(lx.sync_cover(str(self.audio), meta), 'saved')
            self.assertEqual(lx.sync_cover(str(self.audio), meta), 'present')
            self.assertEqual(request.call_count, 1)
        self.assertEqual(self.audio.read_bytes(), b'audio unchanged')
        self.assertEqual(self.audio.with_suffix('.cover.png').read_bytes(), png)

    def test_bad_cover_response_and_write_failure_preserve_audio(self):
        meta = {'picUrl':'https://example.invalid/cover.jpg'}
        for data in (b'<html>error</html>', b'\xff\xd8\xff' + b'x' * (8*1024*1024)):
            with patch.object(lx.urllib.request, 'urlopen', return_value=io.BytesIO(data)):
                self.assertEqual(lx.sync_cover(str(self.audio), meta), 'missing')
        with patch.object(lx.urllib.request, 'urlopen', return_value=io.BytesIO(b'\xff\xd8\xffok\xff\xd9')), \
             patch.object(lx.os, 'replace', side_effect=PermissionError('fixture')):
            self.assertEqual(lx.sync_cover(str(self.audio), meta), 'failed')
        self.assertEqual(self.audio.read_bytes(), b'audio unchanged')
        self.assertEqual(list(self.root.glob('.lume-cover-*')), [])

    def test_missing_ffmpeg_leaves_audio_untouched_instead_of_aborting(self):
        """A customer machine without ffmpeg must still finish the sync.

        The download path converts m4a/aac to mp3 through ffmpeg. On a machine
        that has no ffmpeg on PATH, subprocess raises FileNotFoundError
        ([WinError 2] 系统找不到指定的文件) before the process even starts, so
        nothing catches it: the helper dies and the page reports the whole sync
        as incomplete even though every track already downloaded.
        """
        source = self.root / 'Convert Me.m4a'
        source.write_bytes(b'\x00\x00\x00\x18ftypM4A ' + b'\x00' * 4096)
        original = source.read_bytes()
        with patch.object(lx.subprocess, 'run', side_effect=FileNotFoundError(2, '系统找不到指定的文件。')):
            self.assertIsNone(lx.convert(str(source)))
        self.assertEqual(source.read_bytes(), original, 'audio must survive an unavailable converter')
        self.assertFalse((self.root / 'Convert Me.mp3').exists())

    def test_missing_ffprobe_duration_probe_still_reports_zero(self):
        source = self.root / 'Song - Singer.mp3'
        with patch.object(lx.subprocess, 'run', side_effect=FileNotFoundError(2, '系统找不到指定的文件。')):
            self.assertEqual(lx.audio_seconds(str(source)), 0.0)

    def test_download_stage_completes_when_the_converter_is_unavailable(self):
        db = self.root / 'lx.db'
        conn = sqlite3.connect(db)
        conn.executescript('CREATE TABLE my_list_music_info(id TEXT,listId TEXT,name TEXT,singer TEXT,source TEXT,interval TEXT,meta TEXT);'
                           'CREATE TABLE lyric(id TEXT,source TEXT,type TEXT,text TEXT);')
        conn.execute('INSERT INTO my_list_music_info VALUES(?,?,?,?,?,?,?)',
                     ('1', 'list', 'Fresh', 'Singer', 'tx', '03:00', json.dumps({'songId': '1'})))
        conn.commit()
        conn.close()
        output = []
        url = 'https://example.invalid/a.m4a'
        with patch.object(lx, 'db_path', return_value=str(db)), patch.object(lx, 'load_config', return_value={}), \
             patch.object(lx, 'emit', side_effect=lambda prefix, value: output.append((prefix, value))), \
             patch.object(sys, 'argv', ['lxsync', '--list', 'list', '--out', str(self.root),
                                        '--resolver', 'https://example.invalid/{src}.php?id={id}&level={level}']), \
             patch.object(lx, 'resolve', return_value=url), \
             patch.object(lx, 'download', side_effect=lambda u, d: Path(d).write_bytes(b'\x00\x00\x00\x18ftypM4A ')), \
             patch.object(lx, 'sync_lyrics', return_value='missing'), \
             patch.object(lx, 'sync_cover', return_value='missing'), \
             patch.object(lx.subprocess, 'run', side_effect=FileNotFoundError(2, '系统找不到指定的文件。')):
            self.assertEqual(lx.main(), 0, 'sync must not abort when ffmpeg is missing')
        result = output[-1][1]
        self.assertNotIn('error', result)
        self.assertEqual(result['ok'], 1)
        self.assertEqual(result['converted'], 0)
        self.assertTrue(list(self.root.glob('Fresh - Singer.m4a')), 'the downloaded audio is kept as-is')

    def test_lyrics_only_also_supplements_cover_without_embedding_or_audio_download(self):
        row=self.row(); row['meta']=json.dumps({'picUrl':'https://example.invalid/cover.jpg'})
        with patch.object(lx, 'sync_cover', return_value='saved') as cover, \
             patch.object(lx, 'resolve', side_effect=AssertionError('audio download forbidden')), \
             patch.object(lx, 'embed_cover', side_effect=AssertionError('audio modification forbidden')):
            self.assertEqual(lx.process(0,row,str(self.root),{},'128k',False,True,{},'Song - Singer',True), 'skip')
        cover.assert_called_once_with(str(self.audio), json.loads(row['meta']))

    def test_names_survive_playlist_growth_reordering_and_other_playlists(self):
        first, second = self.row(), self.row('2', 'Other Album')
        self.assertEqual(lx.plan_names([first], str(self.root), True), ['Song - Singer'])
        names = lx.plan_names([second, first], str(self.root), True)
        self.assertEqual(names[1], 'Song - Singer')
        self.assertNotEqual(names[0], names[1])
        (self.root / (names[0]+'.flac')).write_bytes(b'other recording')
        self.assertEqual(lx.plan_names([first, second], str(self.root), True), names[::-1])
        self.assertEqual(lx.plan_names([second], str(self.root), True), names[:1])
        with patch.object(lx, 'resolve', side_effect=AssertionError('repeat audio download')):
            for row, name in zip([second, first], names):
                self.assertEqual(lx.process(0,row,str(self.root),{},'128k',False,False,{},name), 'skip')

    def test_same_recording_uses_one_reservation_and_uppercase_audio_is_reused(self):
        self.audio.rename(self.audio.with_suffix('.MP3'))
        row = self.row()
        names = lx.plan_names([row, row], str(self.root), True)
        self.assertEqual(names, ['Song - Singer', 'Song - Singer'])
        with patch.object(lx, 'resolve', side_effect=AssertionError('duplicate download')):
            self.assertEqual(lx.process(0,row,str(self.root),{},'128k',False,False,{},names[0]), 'skip')

    def test_lyrics_only_adopts_legacy_album_names_without_creating_index(self):
        self.audio.unlink()
        rows = [self.row(), self.row('2', 'Other')]
        for name in lx.legacy_names(rows):
            (self.root / (name+'.mp3')).write_bytes(b'legacy')
        self.assertEqual(lx.plan_names(rows, str(self.root)), lx.legacy_names(rows))
        self.assertFalse((self.root / '.lume-lx-audio-index.json').exists())

    def test_ambiguous_legacy_audio_stops_instead_of_downloading_another_copy(self):
        with self.assertRaisesRegex(ValueError, 'audio-name-conflict'):
            lx.plan_names([self.row(), self.row('2')], str(self.root), True)
        self.assertEqual(list(self.root.glob('*.mp3')), [self.audio])

    def test_corrupt_index_cannot_trigger_redownload_or_escape_music_directory(self):
        index = self.root / '.lume-lx-audio-index.json'
        for content in ('{', '[]', json.dumps({'key':'../elsewhere'})):
            index.write_text(content)
            with self.assertRaises(ValueError):
                lx.plan_names([self.row()], str(self.root), True)


if __name__ == '__main__':
    unittest.main()
