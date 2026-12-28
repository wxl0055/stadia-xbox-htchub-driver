#!/system/bin/sh
#
# Shared, host-testable Magisk migration helpers for Stadia Xbox HtcHub Driver.
#
# Runtime paths can be redirected with STADIA_HTCHUB_TEST_* only by the
# offline test suite.  Magisk never sets those variables; production always
# uses /data/adb and /proc.

stadia_migration_init() {
    STADIA_MIGRATION_ADB_ROOT=${STADIA_HTCHUB_TEST_ADB_ROOT:-/data/adb}
    STADIA_MIGRATION_PROC_ROOT=${STADIA_HTCHUB_TEST_PROC_ROOT:-/proc}
    STADIA_MIGRATION_LEGACY_ID=xbox_bt_ff_htc
    STADIA_MIGRATION_NEW_ID=stadia_xbox_htchub

    STADIA_MIGRATION_LEGACY_MODULE="$STADIA_MIGRATION_ADB_ROOT/modules/$STADIA_MIGRATION_LEGACY_ID"
    STADIA_MIGRATION_LEGACY_PENDING="$STADIA_MIGRATION_ADB_ROOT/modules_update/$STADIA_MIGRATION_LEGACY_ID"
    STADIA_MIGRATION_STATE_DIR="$STADIA_MIGRATION_ADB_ROOT/stadia-htchub-migration"
    STADIA_MIGRATION_BACKUP_ROOT="$STADIA_MIGRATION_STATE_DIR/backups"
    STADIA_MIGRATION_BACKUP_INDEX="$STADIA_MIGRATION_STATE_DIR/backup_path"
    STADIA_MIGRATION_OLD_ENABLED_FILE="$STADIA_MIGRATION_STATE_DIR/old_was_enabled"
    STADIA_MIGRATION_LOG="$STADIA_MIGRATION_STATE_DIR/migration.log"
    STADIA_MIGRATION_BLOCK_REASON=
    STADIA_MIGRATION_NEW_BACKUP=
}

stadia_migration_say() {
    if command -v ui_print >/dev/null 2>&1; then
        ui_print "$1"
    else
        printf '%s\n' "$1"
    fi
    if [ -d "$STADIA_MIGRATION_STATE_DIR" ]; then
        printf '%s\n' "$1" >> "$STADIA_MIGRATION_LOG" 2>/dev/null || true
    fi
}

stadia_migration_is_legacy_module() {
    [ -d "$1" ] &&
        [ -f "$1/module.prop" ] &&
        grep -q '^id=xbox_bt_ff_htc$' "$1/module.prop" 2>/dev/null
}

stadia_migration_read_first_line() {
    [ -r "$1" ] || return 1
    IFS= read -r _stadia_line < "$1" || [ -n "${_stadia_line:-}" ] || return 1
    printf '%s\n' "$_stadia_line"
}

stadia_migration_write_atomic() {
    _stadia_path=$1
    _stadia_value=$2
    _stadia_tmp="${_stadia_path}.tmp.$$"
    printf '%s\n' "$_stadia_value" > "$_stadia_tmp" || return 1
    mv -f "$_stadia_tmp" "$_stadia_path" || {
        rm -f "$_stadia_tmp"
        return 1
    }
}

stadia_migration_listener_running() {
    _stadia_wanted=$1
    for _stadia_comm in "$STADIA_MIGRATION_PROC_ROOT"/[0-9]*/comm; do
        [ -r "$_stadia_comm" ] || continue
        IFS= read -r _stadia_name < "$_stadia_comm" || continue
        [ "$_stadia_name" = "$_stadia_wanted" ] && return 0
    done
    return 1
}

stadia_migration_driver_loaded() {
    [ -r "$STADIA_MIGRATION_PROC_ROOT/modules" ] || return 2
    grep -q '^xboxbt ' "$STADIA_MIGRATION_PROC_ROOT/modules"
}

stadia_migration_backup_valid() {
    _stadia_backup=$1
    case "$_stadia_backup" in
        "$STADIA_MIGRATION_BACKUP_ROOT"/*) ;;
        *) return 1 ;;
    esac
    [ -d "$_stadia_backup/module" ] || return 1
    [ -f "$_stadia_backup/SHA256SUMS.txt" ] || return 1
    (
        cd "$_stadia_backup/module" || exit 1
        sha256sum -c "$_stadia_backup/SHA256SUMS.txt" >/dev/null 2>&1
    )
}

stadia_migration_make_backup() {
    _stadia_stamp=$(date +%Y%m%d-%H%M%S) || return 1
    _stadia_n=0
    while :; do
        _stadia_suffix=
        [ "$_stadia_n" -eq 0 ] || _stadia_suffix="-$_stadia_n"
        _stadia_final="$STADIA_MIGRATION_BACKUP_ROOT/xbox_bt_ff_htc-${_stadia_stamp}-$$${_stadia_suffix}"
        _stadia_work="$STADIA_MIGRATION_BACKUP_ROOT/.incomplete-${_stadia_stamp}-$$${_stadia_suffix}"
        [ ! -e "$_stadia_final" ] && [ ! -e "$_stadia_work" ] && break
        _stadia_n=$((_stadia_n + 1))
    done

    mkdir "$_stadia_work" || return 1
    mkdir "$_stadia_work/module" || {
        rm -rf "$_stadia_work"
        return 1
    }
    cp -a "$STADIA_MIGRATION_LEGACY_MODULE/." "$_stadia_work/module/" || {
        rm -rf "$_stadia_work"
        return 1
    }

    (
        cd "$STADIA_MIGRATION_LEGACY_MODULE" || exit 1
        find . -type f -exec sha256sum {} +
    ) > "$_stadia_work/source.raw" || {
        rm -rf "$_stadia_work"
        return 1
    }
    sort -k2 "$_stadia_work/source.raw" > "$_stadia_work/source.SHA256SUMS" || {
        rm -rf "$_stadia_work"
        return 1
    }
    (
        cd "$_stadia_work/module" || exit 1
        find . -type f -exec sha256sum {} +
    ) > "$_stadia_work/backup.raw" || {
        rm -rf "$_stadia_work"
        return 1
    }
    sort -k2 "$_stadia_work/backup.raw" > "$_stadia_work/SHA256SUMS.txt" || {
        rm -rf "$_stadia_work"
        return 1
    }
    cmp -s "$_stadia_work/source.SHA256SUMS" \
        "$_stadia_work/SHA256SUMS.txt" || {
        rm -rf "$_stadia_work"
        return 1
    }
    rm -f "$_stadia_work/source.raw" "$_stadia_work/backup.raw" || {
        rm -rf "$_stadia_work"
        return 1
    }
    mv "$_stadia_work" "$_stadia_final" || {
        rm -rf "$_stadia_work"
        return 1
    }
    STADIA_MIGRATION_NEW_BACKUP=$_stadia_final
}

# Returns 0 if the legacy module can be isolated for the next boot, 1 on
# ambiguous state, and sets STADIA_MIGRATION_BLOCK_REASON on failure.
stadia_migration_preflight_legacy() {
    if [ -e "$STADIA_MIGRATION_LEGACY_PENDING" ]; then
        STADIA_MIGRATION_BLOCK_REASON="legacy module exists in modules_update; finish that pending install and reboot first"
        return 1
    fi
    if ! stadia_migration_is_legacy_module "$STADIA_MIGRATION_LEGACY_MODULE"; then
        return 0
    fi
    if [ -e "$STADIA_MIGRATION_LEGACY_MODULE/remove" ]; then
        STADIA_MIGRATION_BLOCK_REASON="legacy module has a remove marker; finish removal and reboot first"
        return 1
    fi
    if [ -e "$STADIA_MIGRATION_LEGACY_MODULE/update" ]; then
        STADIA_MIGRATION_BLOCK_REASON="legacy module has an update marker; finish that update and reboot first"
        return 1
    fi
    return 0
}

# Stage a complete backup and disable the old module only after all work that
# can fail has succeeded.  Existing backups are never deleted or overwritten.
stadia_migration_prepare_install() {
    STADIA_MIGRATION_BLOCK_REASON=
    if ! stadia_migration_preflight_legacy; then
        stadia_migration_say "! Migration preflight failed: $STADIA_MIGRATION_BLOCK_REASON"
        return 1
    fi

    if ! stadia_migration_is_legacy_module "$STADIA_MIGRATION_LEGACY_MODULE"; then
        stadia_migration_say "- No legacy xbox_bt_ff_htc module is installed"
        return 0
    fi

    mkdir -p "$STADIA_MIGRATION_BACKUP_ROOT" || {
        stadia_migration_say "! Cannot create migration state directory"
        return 1
    }

    _stadia_old_enabled=0
    [ ! -e "$STADIA_MIGRATION_LEGACY_MODULE/disable" ] && _stadia_old_enabled=1

    _stadia_backup=
    [ -f "$STADIA_MIGRATION_BACKUP_INDEX" ] &&
        _stadia_backup=$(stadia_migration_read_first_line "$STADIA_MIGRATION_BACKUP_INDEX") || true

    if [ -n "$_stadia_backup" ] && stadia_migration_backup_valid "$_stadia_backup"; then
        stadia_migration_say "- Existing verified legacy backup retained: $_stadia_backup"
        _stadia_stored_enabled=$(stadia_migration_read_first_line "$STADIA_MIGRATION_OLD_ENABLED_FILE") || true
        if [ "$_stadia_old_enabled" -eq 1 ]; then
            if [ "$_stadia_stored_enabled" != 1 ]; then
                stadia_migration_write_atomic "$STADIA_MIGRATION_OLD_ENABLED_FILE" 1 || {
                    stadia_migration_say "! Cannot record legacy restore state"
                    return 1
                }
            fi
        elif [ "$_stadia_stored_enabled" != 0 ] && [ "$_stadia_stored_enabled" != 1 ]; then
            stadia_migration_write_atomic "$STADIA_MIGRATION_OLD_ENABLED_FILE" 0 || {
                stadia_migration_say "! Cannot record legacy restore state"
                return 1
            }
        fi
    else
        stadia_migration_say "- Backing up legacy xbox_bt_ff_htc before migration"
        if ! stadia_migration_make_backup; then
            stadia_migration_say "! Legacy module backup failed; legacy module was not changed"
            return 1
        fi
        _stadia_backup=$STADIA_MIGRATION_NEW_BACKUP
        stadia_migration_write_atomic "$STADIA_MIGRATION_BACKUP_INDEX" "$_stadia_backup" || {
            stadia_migration_say "! Cannot record backup path; legacy module was not changed"
            return 1
        }
        stadia_migration_write_atomic "$STADIA_MIGRATION_OLD_ENABLED_FILE" "$_stadia_old_enabled" || {
            stadia_migration_say "! Cannot record legacy state; legacy module was not changed"
            return 1
        }
        stadia_migration_say "- Complete backup created: $_stadia_backup"
    fi

    if [ ! -e "$STADIA_MIGRATION_OLD_ENABLED_FILE" ]; then
        stadia_migration_write_atomic "$STADIA_MIGRATION_OLD_ENABLED_FILE" "$_stadia_old_enabled" || {
            stadia_migration_say "! Cannot record legacy restore state"
            return 1
        }
    fi

    if [ "$_stadia_old_enabled" -eq 1 ]; then
        # Last mutating step: nothing after this may abort the install.
        printf '' > "$STADIA_MIGRATION_LEGACY_MODULE/disable" || {
            stadia_migration_say "! Cannot disable legacy module; legacy module was not changed"
            return 1
        }
        stadia_migration_say "- Legacy xbox_bt_ff_htc disabled for the next boot (files retained)"
    else
        stadia_migration_say "- Legacy xbox_bt_ff_htc was already disabled; leaving state unchanged"
    fi

    if stadia_migration_listener_running xboxbt-uevent; then
        stadia_migration_say "- Legacy listener xboxbt-uevent is running; it will stop at the required reboot"
    fi
    stadia_migration_driver_loaded
    _stadia_driver_rc=$?
    case "$_stadia_driver_rc" in
        0) stadia_migration_say "- Legacy driver xboxbt is loaded; it will be removed at the required reboot" ;;
        1) ;;
        *) stadia_migration_say "- Legacy driver state could not be read from $STADIA_MIGRATION_PROC_ROOT/modules" ;;
    esac
    stadia_migration_say "- Reboot required: new module activates after reboot; do not start it manually while legacy runs"
    return 0
}

# Startup guard used by service.sh.  The legacy listener itself is protected by
# the compatibility flock inside the new listener; this guard additionally
# refuses to start while any legacy module/driver/process is still active.
stadia_migration_service_guard() {
    STADIA_MIGRATION_BLOCK_REASON=
    if [ -e "$STADIA_MIGRATION_LEGACY_PENDING" ]; then
        STADIA_MIGRATION_BLOCK_REASON="legacy module is pending in modules_update"
        return 1
    fi
    if stadia_migration_is_legacy_module "$STADIA_MIGRATION_LEGACY_MODULE"; then
        if [ -e "$STADIA_MIGRATION_LEGACY_MODULE/update" ]; then
            STADIA_MIGRATION_BLOCK_REASON="legacy module is pending update"
            return 1
        fi
        if [ -e "$STADIA_MIGRATION_LEGACY_MODULE/remove" ]; then
            STADIA_MIGRATION_BLOCK_REASON="legacy module is pending removal"
            return 1
        fi
        if [ ! -e "$STADIA_MIGRATION_LEGACY_MODULE/disable" ]; then
            STADIA_MIGRATION_BLOCK_REASON="legacy module xbox_bt_ff_htc is still enabled"
            return 1
        fi
    fi
    if [ ! -r "$STADIA_MIGRATION_PROC_ROOT/modules" ]; then
        STADIA_MIGRATION_BLOCK_REASON="cannot read $STADIA_MIGRATION_PROC_ROOT/modules"
        return 1
    fi
    if grep -q '^xboxbt ' "$STADIA_MIGRATION_PROC_ROOT/modules"; then
        STADIA_MIGRATION_BLOCK_REASON="legacy kernel driver xboxbt is loaded"
        return 1
    fi
    if stadia_migration_listener_running xboxbt-uevent; then
        STADIA_MIGRATION_BLOCK_REASON="legacy listener xboxbt-uevent is running"
        return 1
    fi
    return 0
}

# Restore actions for Magisk's uninstall hook.  Never removes backups/state.
stadia_migration_uninstall() {
    if [ ! -f "$STADIA_MIGRATION_BACKUP_INDEX" ] &&
       [ ! -f "$STADIA_MIGRATION_OLD_ENABLED_FILE" ]; then
        stadia_migration_say "- No Stadia HtcHub migration state to restore"
        return 0
    fi

    _stadia_backup=$(stadia_migration_read_first_line "$STADIA_MIGRATION_BACKUP_INDEX") || true
    _stadia_enable=$(stadia_migration_read_first_line "$STADIA_MIGRATION_OLD_ENABLED_FILE") || true

    if stadia_migration_is_legacy_module "$STADIA_MIGRATION_LEGACY_MODULE"; then
        if [ "$_stadia_enable" = 1 ]; then
            rm -f "$STADIA_MIGRATION_LEGACY_MODULE/disable" || return 1
            stadia_migration_say "- Legacy xbox_bt_ff_htc restored to enabled state (files untouched)"
        else
            stadia_migration_say "- Legacy xbox_bt_ff_htc was disabled before migration; left disabled"
        fi
        return 0
    fi

    if [ "$_stadia_enable" != 1 ]; then
        stadia_migration_say "- Legacy module is absent and was not enabled before migration; backup retained"
        return 0
    fi
    if [ -z "$_stadia_backup" ] || ! stadia_migration_backup_valid "$_stadia_backup"; then
        stadia_migration_say "! Legacy backup is missing or failed verification; automatic restore skipped"
        return 1
    fi

    mkdir -p "$STADIA_MIGRATION_ADB_ROOT/modules" || return 1
    cp -a "$_stadia_backup/module" "$STADIA_MIGRATION_LEGACY_MODULE" || {
        stadia_migration_say "! Could not restore legacy module from backup"
        return 1
    }
    rm -f "$STADIA_MIGRATION_LEGACY_MODULE/disable" || return 1
    if ! stadia_migration_is_legacy_module "$STADIA_MIGRATION_LEGACY_MODULE"; then
        stadia_migration_say "! Restored legacy directory did not contain a valid module.prop"
        return 1
    fi
    stadia_migration_say "- Legacy xbox_bt_ff_htc restored from verified backup; reboot required to activate it"
    return 0
}
