import base64
import importlib.util
from pathlib import Path
import tempfile
import unittest
import zlib

STORE = Path(__file__).resolve().parents[1] / 'overlay/mobile/owl/store.py'


def load():
    spec = importlib.util.spec_from_file_location('owl_store', STORE)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class ShareLinkTests(unittest.TestCase):
    def setUp(self):
        self.store = load()
        self.temporary = tempfile.TemporaryDirectory()
        self.file = Path(self.temporary.name) / 'clock.owl'

    def tearDown(self):
        self.temporary.cleanup()

    def test_a_link_holds_the_file_and_reads_back(self):
        text = 'widget "clock" {\n  // ünïcode stays\n  Text { text: fmtTime(now, "HH:mm") }\n}\n'
        self.file.write_text(text)
        link = self.store.link(self.file)['link']
        self.assertTrue(link.startswith('https://simonschubert.github.io/omarchy-widgets/w#owl1.'))
        data = link.split('owl1.', 1)[1]
        # Unpadded base64url of raw DEFLATE, as omalauncher's Share.encode writes.
        self.assertNotIn('=', data)
        raw = base64.urlsafe_b64decode(data + '=' * (-len(data) % 4))
        self.assertEqual(zlib.decompressobj(-15).decompress(raw).decode(), text)
        self.assertEqual(self.store.shared(link)['text'], text)

    def test_a_file_too_big_for_a_widget_is_refused(self):
        self.file.write_bytes(b'x' * (self.store.MAX_BYTES + 1))
        with self.assertRaises(ValueError):
            self.store.link(self.file)


class ReviewCopyTests(unittest.TestCase):
    def setUp(self):
        self.store = load()
        self.temporary = tempfile.TemporaryDirectory()
        self.widgets = Path(self.temporary.name)
        self.store.widgets_dir = lambda: self.widgets

    def tearDown(self):
        self.temporary.cleanup()

    def test_a_shared_widget_waits_for_review_where_nothing_loads_it(self):
        result = self.store.save_review('shared-clock.owl', 'widget "clock" { Text { text: 1 } }')
        self.assertEqual(result['path'], '.review/shared-clock.owl')
        self.assertEqual((self.widgets / '.review/shared-clock.owl').read_text(), 'widget "clock" { Text { text: 1 } }')
        self.assertEqual(list(self.widgets.glob('*.owl')), [])

    def test_only_a_shared_name(self):
        for name in ('../x.owl', 'clock.owl', 'shared-../x.owl'):
            with self.assertRaises(ValueError):
                self.store.save_review(name, 'widget { }')


class SwipeUpTests(unittest.TestCase):
    def setUp(self):
        self.store = load()
        self.temporary = tempfile.TemporaryDirectory()
        self.style = Path(self.temporary.name) / 'omalauncher/style.toml'
        self.store.style_path = lambda: self.style

    def tearDown(self):
        self.temporary.cleanup()

    def test_a_new_file_gets_a_gestures_table(self):
        self.store.swipe_up('drawer.owl')
        self.assertEqual(self.style.read_text(), '[gestures]\nswipe-up = "drawer.owl"\n')

    def test_the_rest_of_the_file_stays(self):
        self.style.parent.mkdir(parents=True)
        self.style.write_text('# mine\ntheme = "tokyo"\ngestures.swipe-up = "old.owl"\n\n[tiles]\ngap = 4\n')
        self.store.swipe_up('drawer.owl')
        self.assertEqual(self.style.read_text(), '# mine\ntheme = "tokyo"\n\n[tiles]\ngap = 4\n\n[gestures]\nswipe-up = "drawer.owl"\n')
        self.store.swipe_up('none')
        self.assertEqual(self.style.read_text(), '# mine\ntheme = "tokyo"\n\n[tiles]\ngap = 4\n\n[gestures]\n')

    def test_an_existing_table_takes_it(self):
        self.style.parent.mkdir(parents=True)
        self.style.write_text('[gestures]\nswipe-down = "news.owl"\nswipe-up = "a.owl"\n')
        self.store.swipe_up('b.owl')
        self.assertEqual(self.style.read_text(), '[gestures]\nswipe-up = "b.owl"\nswipe-down = "news.owl"\n')

    def test_only_a_file_name(self):
        with self.assertRaises(ValueError):
            self.store.swipe_up('../x.owl')


if __name__ == '__main__':
    unittest.main()
