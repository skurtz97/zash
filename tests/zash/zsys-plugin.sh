# Dynamically loadable zsys.so builtin (backed by libzsys.so).
helper=$(command -v now 2>/dev/null || true)
bdir=${helper%/helpers/now}
plug=${ZASH_PLUGIN_DIR:-$bdir/plugins}/zsys.so
[ -f "$plug" ] || exit 77

builtin -f "$plug" || exit 1

zsys caps -p | grep -q '^ZSYS_VERSION=' && echo "caps: ok"
zsys stck | grep -q '^STCK=' && echo "stck: ok"
zsys abend 0C4 | grep -q '^S0C4:.*Protection' && echo "abend: ok"
zsys errno2 0594003D | grep -q '0x0594003D mod=0x0594 rsn=0x003D' && echo "errno2: ok"

if [ "$(uname -s)" = "OS/390" ]; then
    zsys sys -p | grep -q '^ZSYS_SYSNAME=.' || exit 1
    zsys sec -p | grep -q '^ZSYS_USERID=.' || exit 1
    zsys mem -p | grep -q '^ZSYS_MEMLIMIT_MB=' || exit 1
    zsys parmlib | grep -q '\.' || exit 1
    zsys tiot | grep -q '^job=' || exit 1
    zsys rmon -p | grep -q '^ZSYS_RMON_PROCS=' || exit 1
    zsys csrsi -p | grep -q '^ZSYS_CPC_TYPE=' || exit 1
    zsys sym '&SYSNAME.' | grep -q '.' || exit 1
    zsys srm -p | grep -q '^ZSYS_SRM_UIC=' || exit 1
    zsys hw -p | grep -q '^ZSYS_HW_ZARCH=1' || exit 1
    zsys enq SYSDSN 'SYS1.*' | grep -q '^SYSDSN' || exit 1
    zsys dsn SYS1.PARMLIB | grep -q '^dsn=SYS1.PARMLIB ' || exit 1
    zsys nt set task ZASHTEST01 0102030405060708090A0B0C0D0E0F10 || exit 1
    nt_tmp=${TMPDIR:-.}/zash-nt-$$.out
    zsys nt get task ZASHTEST01 >"$nt_tmp" || exit 1
    grep -q '^0102030405060708090A0B0C0D0E0F10$' "$nt_tmp" || exit 1
    rm -f "$nt_tmp"
    zsys nt del task ZASHTEST01 || exit 1
fi
echo "platform: ok"

builtin -d zsys && echo "unload: ok"
command -v zsys >/dev/null 2>&1 || echo "gone: ok"
