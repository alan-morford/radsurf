# Shared settings for the RadSurf scripts (sourced, not run).
# Override any of these in the environment, or in scripts/local.sh (not in git).
[ -f "$NSROOT/scripts/local.sh" ] && . "$NSROOT/scripts/local.sh"

# novacom, the webOS SDK's device tool. With the TouchPad on USB to a Windows
# PC and the build in WSL, use the Windows novacom.exe (WSL cannot see USB).
: "${NOVACOM:=/mnt/c/Program Files (x86)/HP webOS/SDK/bin/novacom.exe}"
# With more than one device attached, set NOVACOM_DEVICE to the TouchPad's
# nduid (see: novacom -l).
NOVACOM_DEV=${NOVACOM_DEVICE:+-d $NOVACOM_DEVICE}
export NSROOT NOVACOM NOVACOM_DEVICE NOVACOM_DEV
