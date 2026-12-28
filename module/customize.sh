#!/system/bin/sh

# Magisk's installer can drop executable bits from module files. Set them
# explicitly so the boot service and native listener actually run.
ui_print "- Setting executable permissions"
set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/service.sh" 0 0 0755
set_perm "$MODPATH/xboxbt-uevent" 0 0 0755
