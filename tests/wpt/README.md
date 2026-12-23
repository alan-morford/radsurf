# WPT reftests on the TouchPad

Runs Web Platform Tests reference tests (test page vs. reference page, each
drawn off-screen at 800x600 and compared pixel by pixel) inside RadSurf on the
device.

Setup (once):
- Get the WPT test files (a sparse checkout of `css/` and `common/` from
  https://github.com/web-platform-tests/wpt is enough) and copy them to
  `/media/internal/.wpt` on the device.
- Copy `wptsrv.js` to `/media/internal/wptsrv.js` (a small static server on
  port 8034; it serves `.xht` as HTML, since NetSurf parses XHTML with its
  HTML parser).

Run: `tests/wpt/run-reftests.sh LABEL AREA-REGEX [MAX]`, for example
`tests/wpt/run-reftests.sh flex css-flexbox`. Results go to
`tests/wpt/results/LABEL.txt` (`REFTEST PASS|FAIL|TIMEOUT ndiff url` lines).
`reftests.txt` lists the test/reference pairs. If
`/media/internal/.netsurf/rt-dump` exists, failing pairs are saved as PPM
images in `/media/internal/.netsurf/rt/`.
