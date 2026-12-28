#!/system/bin/sh
#
# Executed by Magisk when this module is removed.  Restore the legacy module
# enable state when this installer was the one that disabled it.  Preserve all
# migration state and backups.

MODDIR=${0%/*}
if [ ! -r "$MODDIR/migration_lib.sh" ]; then
    printf '%s\n' "ERROR: Stadia HtcHub uninstall: migration_lib.sh is missing" >&2
    exit 1
fi
. "$MODDIR/migration_lib.sh"
stadia_migration_init
stadia_migration_uninstall
exit $?
