import QtQuick
import QtTest
import "qr.js" as Qr

// The share sheet's QR codes (overlay/mobile/qr.js): the version that holds
// the text, finder patterns where scanners look, and the limit. Decoding was
// checked with zbarimg across versions 1 to 40 when it was written.
TestCase {
    name: "Qr"

    function test_small_text_is_version_one_with_its_finders() {
        const q = Qr.encode("hello");
        compare(q.version, 1);
        compare(q.size, 21);
        // A finder's dark ring and light ring, and its separator.
        verify(q.dark(0, 0));
        verify(!q.dark(1, 1));
        verify(q.dark(3, 3));
        verify(!q.dark(7, 7));
        verify(q.dark(20, 0));
        verify(q.dark(0, 20));
        // The dark module beside the bottom-left finder.
        verify(q.dark(8, 13));
    }

    function test_a_whole_widget_link_fits_at_low() {
        let text = "https://simonschubert.github.io/omarchy-widgets/w#owl1.";
        while (text.length < 2953) text += "x";
        const q = Qr.encode(text, 0);
        compare(q.version, 40);
        compare(q.size, 177);
        compare(Qr.encode(text + "x", 0), null);
    }

    function test_error_correction_rises_while_it_fits() {
        // 5 bytes fit version 1 at H as well.
        compare(Qr.encode("hello", 1).ecl, 3);
    }
}
