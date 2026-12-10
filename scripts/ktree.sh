#!/bin/sh
# ktree.sh {init|sync|patches} — kernel work tree for linux-postmarketos-mediatek-mt6735 (Lotus S3).
# Runs inside the build container: ~/nura-work/nura.sh sh /work/scripts/ktree.sh <cmd>
#   init     extract the source tarball to /pmb/ksrc/tree, commit "base", apply the package patches (one commit each)
#   sync     copy charger/mt6328-charger.{c,-calc.h} into drivers/power/supply/
#   patches  regenerate the package patches from the tree: git format-patch base..HEAD (0001, 0002, ...)
set -e
TREE=/pmb/ksrc/tree
TARBALL=/pmb/cache_distfiles/linux-v7.0.10-mt6735.tar.gz
PKG=/work/pmaports/device/testing/linux-postmarketos-mediatek-mt6735
G="git -C $TREE -c user.name=nura-builder -c user.email=builder@localhost"

case "$1" in
init)
	rm -rf "$TREE"; mkdir -p "$TREE"
	tar xzf "$TARBALL" -C "$TREE" --strip-components=1
	$G init -q
	$G add -A >/dev/null
	$G commit -qm base
	$G tag -f base >/dev/null
	for p in "$PKG"/0*.patch; do
		if head -1 "$p" | grep -q '^From '; then
			$G am -q "$p"
		else
			# plain diff: apply and commit with the file name as the subject
			$G apply "$p"
			$G add -A >/dev/null
			$G commit -qm "$(basename "$p" .patch | sed 's/^[0-9]*-//')"
		fi
	done
	$G log --oneline
	;;
sync)
	cp /work/charger/mt6328-charger.c /work/charger/mt6328-charger-calc.h "$TREE/drivers/power/supply/"
	$G status --short
	;;
patches)
	rm -f "$PKG"/0*.patch
	$G format-patch -q --no-signature --zero-commit -o "$PKG" base..HEAD
	ls "$PKG"/0*.patch
	;;
*)
	echo "usage: ktree.sh init|sync|patches" >&2; exit 1
	;;
esac
