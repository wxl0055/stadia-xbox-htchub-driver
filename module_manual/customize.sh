#!/system/bin/sh

# Magisk's installer can drop executable bits from module scripts. Set them
# explicitly so Action and the test binary can run.
ui_print "- Setting executable permissions"
set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/action.sh" 0 0 0755
set_perm "$MODPATH/ff_rumble_test" 0 0 0755
