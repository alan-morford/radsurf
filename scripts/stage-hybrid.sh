#!/bin/bash
NSROOT=${NSROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}; case "$NSROOT" in */tests) NSROOT=${NSROOT%/tests};; esac; . "$NSROOT/scripts/settings.sh"
# Assemble the hybrid (Enyo + plugin) webOS app and package it. Output in ~/ns/out
set -e
. $NSROOT/scripts/env.sh
NS=$NSROOT/netsurf-all-3.11/netsurf
APP=$NSROOT/app/com.radsurf.browser
rm -rf $APP; mkdir -p $APP/res
${CROSS}strip -o $APP/netsurf $NS/nsfb
cp -rL $NS/frontends/framebuffer/res/. $APP/res/
cp -f $NS/resources/SearchEngines $APP/res/
cp -f $NSROOT/deps/cacert.pem $APP/res/ca-bundle.crt
rm -rf $APP/res/icons $APP/res/pointers $APP/res/throbber $APP/res/fonts
cp -r $NSROOT/webos/hybrid/. $APP/
cp -f $NSROOT/webos/icon.png $APP/
# no editor backups in the package
find $APP -name '*.bak' -delete
# RadSurf's start page replaces NetSurf's in every language
for f in $APP/res/*/welcome.html; do cp -f $APP/res/welcome.html "$f"; done
# release: drop the debug hooks from the Enyo side
sed -i '/DEBUG-BEGIN/,/DEBUG-END/d' $APP/app.js
mkdir -p $NSROOT/out; cd $NSROOT/out
/opt/PalmSDK/Current/bin/palm-package $APP
# optionally copy the package somewhere else too (e.g. a shared folder)
if [ -n "$IPK_COPY_DIR" ]; then
  V=$(sed -n 's/.*"version" *: *"\([^"]*\)".*/\1/p' $APP/appinfo.json)
  cp -f "$NSROOT/out/com.radsurf.browser_${V}_all.ipk" "$IPK_COPY_DIR/" && echo "copied to $IPK_COPY_DIR"
fi
