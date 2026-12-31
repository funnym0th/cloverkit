#!/bin/sh
set -eu
setup=$1
src=$2
root=$(mktemp -d)
trap 'rm -r "$root"' EXIT
mkdir -p "$root/bin" "$root/run" "$root/usr/lib/udev/rules.d" "$root/etc/udev/rules.d"
export log="$root/events"
cat >"$root/bin/udevadm" <<'MOCK'
#!/bin/sh
echo "$*" >> "$log"
test "$*" = "control --reload-rules" && test "${fail:-}" != yes
MOCK
chmod +x "$root/bin/udevadm"
# Replace the prior release digest with a harmless sentinel for this isolated run.
digest=$(printf legacy | sha256sum)
sed -e "s|^PATH=|PATH=$root/bin:|" -e "s|dir=/etc/|dir=$root/etc/|" \
    -e "s|9>/run/|9>$root/run/|" -e "s| /| $root/|g" \
    -e "s|$root/dev/null|/dev/null|g" \
    -e "s/5de3298b143e916f4ea89404e258e3d6da8f44023c2a85aa440db1c81b83ded5/${digest%% *}/" \
    "$setup" > "$root/setup"
if grep -Eq '[ =>]/(etc|run|usr|lib)/' "$root/setup"; then exit 1; fi
dir=$root/etc/udev/rules.d
new=$dir/70-cloverkit-fel.rules
old=$dir/99-hakchi.rules
vendor=$root/usr/lib/udev/rules.d/99-hakchi.rules
run() { sh "$root/setup"; }
reject() { if run 2>"$root/error"; then exit 1; fi; }
run
cmp "$new" "$src/udev/70-cloverkit-fel.rules"
test "$(grep -vE '^(#|$)' "$new")" = 'SUBSYSTEM=="usb", ENV{DEVTYPE}=="usb_device", ATTR{idVendor}=="1f3a", ATTR{idProduct}=="efe8", TAG+="uaccess"'
test ! -L "$old"
test "$(cat "$log")" = "control --reload-rules"
rm "$new"
ln -s "$root/missing" "$new"
reject
test ! -e "$root/missing"
rm "$new"
echo custom >"$new"
reject
test "$(cat "$new")" = custom
rm "$new"
echo custom >"$old"
reject
test "$(cat "$old")" = custom
test ! -e "$new"
rm "$old"
ln -s "$root/missing" "$old"
reject
rm "$old"
printf legacy >"$vendor"
run
test "$(readlink "$old")" = /dev/null
test "$(cat "$vendor")" = legacy
rm "$old" "$new"
printf legacy >"$old"
echo existing >"$old.disabled"
reject
test ! -e "$new"
test "$(cat "$old.disabled")" = existing
test "$(cat "$old")" = legacy
rm "$old.disabled"
run
run
test "$(cat "$old.disabled")" = legacy
test "$(readlink "$old")" = /dev/null
export fail=yes
reject
grep -q 'Reload udev' "$root/error"
