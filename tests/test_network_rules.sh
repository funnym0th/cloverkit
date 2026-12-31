#!/bin/sh
set -eu
setup=$1
src=$2
root=$(mktemp -d)
trap 'rm -r "$root"' EXIT
mkdir "$root/bin"
export log="$root/events"
cat >"$root/bin/nmcli" <<'MOCK'
#!/bin/sh
echo "${0##*/} $*" >> "$log"
test "${fail:-}" != "${0##*/}"
MOCK
chmod +x "$root/bin/nmcli"
ln -s nmcli "$root/bin/udevadm"
# Exercise the actual embedded script, with all privileged paths redirected.
sed -e "s|^PATH=|PATH=$root/bin:|" -e "s|=/etc/|=$root/etc/|g" \
    -e "s|9>/run/|9>$root/|" "$setup" > "$root/setup"
if grep -Eq '[=>]/(etc|run)/' "$root/setup"; then exit 1; fi
nm="$root/etc/NetworkManager/conf.d/90-cloverkit.conf"
rule="$root/etc/udev/rules.d/70-cloverkit-console-net.rules"
run() { sh "$root/setup" "$1"; }
reject() { if run "$1" 2>"$root/error"; then exit 1; fi; }
pair() {
    cmp "$nm" "$src/packaging/90-cloverkit.conf"
    cmp "$rule" "$src/udev/70-cloverkit-console-net.rules"
}
absent() { test ! -e "$nm"; test ! -e "$rule"; }
install_order='nmcli general reload conf
udevadm control --reload-rules'
remove_order='udevadm control --reload-rules
nmcli general reload conf'
run install
pair
test "$(cat "$log")" = "$install_order"
grep -Fxq 'allowed-connections=id:CloverKit\sUSB' "$nm"
grep -Fxq 'no-auto-default+=interface-name:hakchi*' "$nm"
grep -Fxq 'match-device=interface-name:hakchi*' "$nm"
grep -Fxq 'SUBSYSTEM=="net", ACTION=="add", SUBSYSTEMS=="usb", ATTRS{manufacturer}=="hakchi", ATTRS{product}=="classic", ENV{IFINDEX}=="?*", NAME="hakchi$env{IFINDEX}"' "$rule"
run install
pair
for fail in nmcli udevadm; do
    export fail
    reject remove
    pair
done
unset fail
: >"$log"
run remove
absent
test "$(cat "$log")" = "$remove_order"
for fail in nmcli udevadm; do
    export fail
    reject install
    absent
done
unset fail
echo custom >"$nm"
reject install
reject remove
test "$(cat "$nm")" = custom
test ! -e "$rule"
rm "$nm"
ln -s "$root/missing" "$rule"
reject install
reject remove
test -L "$rule"
test ! -e "$nm"
# Package hooks must never trigger unrelated devices.
for hook in postinst postrm; do
    : >"$log"
    PATH="$root/bin" /bin/sh "$src/packaging/$hook"
    expected=$install_order
    if [ "$hook" = postrm ]; then expected=$remove_order; fi
    test "$(cat "$log")" = "$expected"
done
