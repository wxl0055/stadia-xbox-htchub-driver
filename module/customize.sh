#!/system/bin/sh
#
# Sourced by Magisk's module installer.  Do not call exit from this file.

ui_print "- Setting executable permissions"
if ! set_perm_recursive "$MODPATH" 0 0 0755 0644; then
    abort "! Cannot set module permissions"
    return 1
fi
if ! set_perm "$MODPATH/service.sh" 0 0 0755 ||
   ! set_perm "$MODPATH/uninstall.sh" 0 0 0755 ||
   ! set_perm "$MODPATH/stadia-htchub-uevent" 0 0 0755; then
    abort "! Cannot set executable permissions"
    return 1
fi

if [ ! -r "$MODPATH/migration_lib.sh" ]; then
    abort "! Missing migration_lib.sh; refusing to install an unguarded module"
    return 1
fi
. "$MODPATH/migration_lib.sh"
stadia_migration_init

if ! stadia_migration_prepare_install; then
    abort "! Migration check failed; v1.0.0 was not installed and the legacy module was left unchanged"
    return 1
fi
