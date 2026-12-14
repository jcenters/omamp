"""Source contracts for text delegates and allocation guards (no OOM required)."""
from pathlib import Path
import re
import unittest

SRC = Path(__file__).resolve().parents[1] / 'src'


class UiGuards(unittest.TestCase):
    def test_external_labels_explicitly_render_plain_text(self):
        for name in ('Main.qml', 'ServiceDialog.qml'):
            code = (SRC / name).read_text()
            for match in re.finditer(r'(?m)^( *)[^\n]*?\bLabel \{\n(.*?)^\1\}', code, re.S):
                label = match[2]
                binding = re.search(r'(?m)^ *text: (.*(?:\n *[?:].*)*)', label)
                if binding and re.search(r'modelData|backend\.|serviceLabel|dialogError|^\{', binding[1]):
                    with self.subTest(binding=binding[1].splitlines()[0]):
                        self.assertIn('textFormat: Text.PlainText', label)

    def test_pixel_writes_check_the_writable_pointer(self):
        code = (SRC / 'dotmatrixdisplay.cpp').read_text()
        for image in ('m_bgImage', 'm_frameImage'):
            with self.subTest(image=image):
                start = code.index('auto *bits = reinterpret_cast<uint32_t *>(' + image + '.bits())')
                end = code.index('for (int r', start)
                self.assertRegex(code[start:end], r'if \(!bits\)\s*(?:\{\s*)?return;')
        self.assertNotIn('std::memcpy(m_frameImage.bits()', code)


if __name__ == '__main__':
    unittest.main()
