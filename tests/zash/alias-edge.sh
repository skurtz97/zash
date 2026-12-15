# alias/unalias edge cases: sorted listing, -x, -t -, missing tracked, bad opts.
alias zzz=3 aaa=1 mmm=2
alias
unalias -a
echo "after-clear:$(alias)"

# Exported alias (-x) and listing.
alias -x exp_b=2 exp_a=1
alias -x
unalias -a

# Tracked alias (-t): missing command fails, -t - refreshes along PATH.
alias -t nonexistent_cmd_zash_test_xyz 2>/dev/null
echo "missing-tracked=$?"

# Create a temp bin dir with a dummy executable and test alias -t and -t -.
d1="$PWD/bin1"
d2="$PWD/bin2"
mkdir -p "$d1" "$d2"
printf '#!/bin/sh\necho one\n' > "$d1/mytool"
printf '#!/bin/sh\necho two\n' > "$d2/mytool"
chmod +x "$d1/mytool" "$d2/mytool"
oldpath=$PATH
PATH="$d1:$oldpath"
alias -t mytool
case $(alias -t) in
    *"$d1/mytool"*) echo "tracked-d1=ok" ;;
    *) echo "tracked-d1=fail:$(alias -t)" ;;
esac
PATH="$d2:$oldpath"
alias -t -
case $(alias -t) in
    *"$d2/mytool"*) echo "tracked-d2=ok" ;;
    *) echo "tracked-d2=fail:$(alias -t)" ;;
esac
PATH=$oldpath
unalias -a

# Bad options return 2.
alias -Z 2>/dev/null
echo "alias-badopt=$?"
unalias -Z 2>/dev/null
echo "unalias-badopt=$?"
