#!/bin/bash
NSROOT=${NSROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}; case "$NSROOT" in */tests) NSROOT=${NSROOT%/tests};; esac; . "$NSROOT/scripts/settings.sh"
# Push freshly built binary (and the Enyo side) into the installed hybrid app and relaunch it
set -e
. $NSROOT/scripts/env.sh
S=${TMPDIR:-/tmp}/nsdeploy; mkdir -p $S
${CROSS}strip -o $S/netsurf.bin $NSROOT/netsurf-all-3.11/netsurf/nsfb
$NSROOT/tools/devput $S/netsurf.bin /media/internal/.netsurf.bin
tar -C $NSROOT/webos/hybrid -cf $S/hyb.tar .
# the UA stylesheets ship in res/ too: keep them in step with the build
R=$NSROOT/netsurf-all-3.11/netsurf/resources
tar -C $R --transform 's|^|res/|' -rf $S/hyb.tar default.css quirks.css internal.css adblock.css
$NSROOT/tools/devput $S/hyb.tar /media/internal/.hyb.tar
$NSROOT/tools/devclose >/dev/null
if [ -n "$NOINJECT" ]; then INJ="rm -f /media/internal/.netsurf/debug-inject"; else INJ="touch /media/internal/.netsurf/debug-inject"; fi
$NSROOT/tools/dev "A=/media/cryptofs/apps/usr/palm/applications/com.radsurf.browser; cp /media/internal/.netsurf.bin \$A/netsurf && chmod 755 \$A/netsurf; tar -o -C \$A -xf /media/internal/.hyb.tar; rm /media/internal/.netsurf.bin /media/internal/.hyb.tar; mkdir -p /media/internal/.netsurf; $INJ; luna-send -n 1 palm://com.palm.applicationManager/rescan '{}' </dev/null >/dev/null; luna-send -n 1 palm://com.palm.display/control/setState '{\"state\":\"on\"}' </dev/null >/dev/null 2>&1; luna-send -n 1 palm://com.palm.applicationManager/launch '{\"id\":\"com.radsurf.browser\"${1:+,\"params\":{\"target\":\"$1\"}}}' </dev/null"
