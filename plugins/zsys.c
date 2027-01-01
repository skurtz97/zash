/**
 * @file zsys.c
 * @brief Dynamically loadable `zsys` builtin plugin (`zsys.so`) backed by
 *        `libzsys.so`.
 *
 * Exposes MVS, RACF/SAF, 64-bit memory, IPL PARMLIB, TIOT, STCK TOD clock,
 * USS file tag / extended attribute, abend / errno2, subsystem, LNKLST, APF,
 * JES2 job, BPX4RMG, CSRSI, and ASASYMBF queries directly inside `zash`.
 */
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include <zsys/zsys.h>

#include "../include/zash_builtin.h"

/** @brief Print `zsys` usage diagnostic. */
static int zsys_usage(const zash_host_api *api) {
    api->warn("usage: zsys <caps|sys|sec|mem|parmlib|tiot|stck|extattr|"
              "abend|errno2|subsys|lnklst|apf|jobs|rmon|csrsi|sym> [args]");
    return 2;
}

/** @brief `zsys caps` -- report libzsys version and platform capabilities. */
static int cmd_caps(const zash_host_api *api, bool parseable) {
    zsys_caps c;
    zsys_get_caps(&c);
    if (parseable) {
        api->out_printf("ZSYS_VERSION=%s\nZSYS_IS_ZOS=%d\nZSYS_HAS_CVT=%d\n"
                        "ZSYS_HAS_BPX4=%d\nZSYS_HAS_OS31=%d\n",
                        c.version, c.is_zos ? 1 : 0, c.has_cvt ? 1 : 0,
                        c.has_bpx4 ? 1 : 0, c.has_os31 ? 1 : 0);
        return 0;
    }
    api->out_printf("libzsys %s (zos=%d cvt=%d bpx4=%d os31=%d)\n", c.version,
                    c.is_zos ? 1 : 0, c.has_cvt ? 1 : 0, c.has_bpx4 ? 1 : 0,
                    c.has_os31 ? 1 : 0);
    return 0;
}

/** @brief `zsys sys [-p]` -- MVS system identity, IPL, and storage summary. */
static int cmd_sys(const zash_host_api *api, bool parseable) {
    zsys z;
    if (!zsys_read(&z)) {
        api->warn("zsys sys: unavailable on this platform");
        return 1;
    }
    if (parseable) {
        api->out_printf("ZSYS_SYSNAME=%s\nZSYS_SYSPLEX=%s\nZSYS_SMFID=%s\n"
                        "ZSYS_PROD=%s\nZSYS_VER=%s\nZSYS_LPAR=%s\n"
                        "ZSYS_IPLVOL=%s\nZSYS_NJOBS=%d\n",
                        z.sysname, z.sysplex, z.smfid, z.prod_name, z.prod_ver,
                        z.lpar_name, z.ipl_vol, z.njobs);
        return 0;
    }
    api->out_printf("%-12s %s (%s %s)\n", "system", z.sysname, z.prod_name,
                    z.prod_ver);
    api->out_printf("%-12s %s (SMFID %s, LPAR %s)\n", "sysplex", z.sysplex,
                    z.smfid, z.lpar_name);
    api->out_printf("%-12s vol=%s dev=%s loadparm=%s\n", "ipl", z.ipl_vol,
                    z.ipl_dev, z.loadparm);
    if (z.ipl_ok)
        api->out_printf("%-12s %04u-%02u-%02u %02u:%02u:%02u\n", "ipl_time",
                        z.ipl.year, z.ipl.month, z.ipl.day, z.ipl.hour,
                        z.ipl.minute, z.ipl.second);
    api->out_printf("%-12s %d / %u\n", "addr_spaces", z.njobs, z.slots);
    return 0;
}

/** @brief `zsys sec [-p]` -- RACF/SAF security identity from ACEE + RCVT. */
static int cmd_sec(const zash_host_api *api, bool parseable) {
    zsys_security s;
    if (!zsys_security_read(&s)) {
        api->warn("zsys sec: unavailable on this platform");
        return 1;
    }
    if (parseable) {
        api->out_printf("ZSYS_SEC_PRODUCT=%s\nZSYS_USERID=%s\nZSYS_GROUP=%s\n"
                        "ZSYS_SPECIAL=%d\nZSYS_OPERATIONS=%d\n"
                        "ZSYS_AUDITOR=%d\nZSYS_PROTECTED=%d\n",
                        s.product, s.userid, s.group, s.special ? 1 : 0,
                        s.operations ? 1 : 0, s.auditor ? 1 : 0,
                        s.protected_id ? 1 : 0);
        return 0;
    }
    api->out_printf(
        "product=%s userid=%s group=%s proc=%s"
        " flags=%s%s%s%s\n",
        s.product[0] ? s.product : "-", s.userid, s.group,
        s.procname[0] ? s.procname : "-", s.special ? "SPECIAL " : "",
        s.operations ? "OPERATIONS " : "", s.auditor ? "AUDITOR " : "",
        s.protected_id ? "PROTECTED" : "");
    return 0;
}

/** @brief `zsys mem [-p]` -- 64-bit address-space memory (RAX). */
static int cmd_mem(const zash_host_api *api, bool parseable) {
    zsys_mem64 m;
    if (!zsys_mem64_read(&m)) {
        api->warn("zsys mem: unavailable on this platform");
        return 1;
    }
    if (parseable) {
        api->out_printf("ZSYS_REAL_FRAMES=%" PRIu32 "\n"
                        "ZSYS_MEMLIMIT_MB=%" PRIu64 "\n"
                        "ZSYS_ALLOC64_BYTES=%" PRIu64 "\n"
                        "ZSYS_HWM64_BYTES=%" PRIu64 "\n",
                        m.real_frames, m.memlimit_mb, m.alloc_bytes,
                        m.hwm_bytes);
        return 0;
    }
    api->out_printf("real_frames=%" PRIu32 " memlimit=%" PRIu64
                    "M alloc64=%" PRIu64 " hidden=%" PRIu64 " hwm=%" PRIu64
                    "\n",
                    m.real_frames, m.memlimit_mb, m.alloc_bytes, m.hidden_bytes,
                    m.hwm_bytes);
    return 0;
}

/** @brief `zsys parmlib` -- active IPL PARMLIB concatenation from IPA. */
static int cmd_parmlib(const zash_host_api *api) {
    zsys_parmlib p;
    if (!zsys_parmlib_read(&p)) {
        api->warn("zsys parmlib: unavailable on this platform");
        return 1;
    }
    if (p.ieasym[0])
        api->out_printf("IEASYM=%s\n", p.ieasym);
    for (int32_t i = 0; i < p.nentry; i++) {
        const zsys_parmlib_entry *e = &p.entry[i];
        api->out_printf("%-44s %-6s%s\n", e->dsn, e->vol[0] ? e->vol : "*CAT*",
                        e->is_default ? " (default)" : "");
    }
    return 0;
}

/** @brief Callback printing each allocated TIOT DD name. */
static void tiot_dd_cb(const char *name, [[maybe_unused]] char type,
                       void *arg) {
    const zash_host_api *api = arg;
    api->out_printf("  DD:%s\n", name);
}

/** @brief `zsys tiot` -- current job/step/procstep and allocated DDs. */
static int cmd_tiot(const zash_host_api *api) {
    char job[9], step[9], pstep[9];
    if (!zsys_tiot_read(job, sizeof job, step, sizeof step, pstep, sizeof pstep,
                        nullptr, nullptr)) {
        api->warn("zsys tiot: unavailable on this platform");
        return 1;
    }
    api->out_printf("job=%s step=%s procstep=%s\n", job, step,
                    pstep[0] ? pstep : "-");
    (void)zsys_tiot_read(nullptr, 0, nullptr, 0, nullptr, 0, tiot_dd_cb,
                         (void *)api);
    return 0;
}

/** @brief `zsys stck` -- hardware TOD clock and CVTEXT2 offsets. */
static int cmd_stck(const zash_host_api *api) {
    uint64_t tod = zsys_stck_now();
    int64_t leap_us = 0, tz_us = 0;
    char utc[32] = {};
    char loc[32] = {};
    bool have_off = zsys_time_offsets(&leap_us, &tz_us);
    (void)zsys_stck_fmt(tod, -leap_us, utc, sizeof utc);
    api->out_printf("STCK=%016" PRIX64 " UTC=%s", tod, utc);
    if (have_off && zsys_stck_fmt(tod, tz_us - leap_us, loc, sizeof loc))
        api->out_printf(" LOCAL=%s LEAP_US=%" PRId64 " TZ_US=%" PRId64, loc,
                        leap_us, tz_us);
    api->out_printf("\n");
    return 0;
}

/** @brief `zsys extattr <path>` -- USS file tag and extended attributes. */
static int cmd_extattr(const zash_host_api *api, const char *path) {
    zsys_file_tag ft;
    zsys_extattr ea;
    if (!zsys_file_tag_get(path, &ft) || !zsys_extattr_get(path, &ea)) {
        api->warn("zsys extattr: %s: %s", path, strerror(errno));
        return 1;
    }
    api->out_printf("%s: tag=%s(%u,%s) extattr=%c%c%c%c (0x%08" PRIX32 ")\n",
                    path, ft.codeset, (unsigned)ft.ccsid,
                    ft.text ? "txt" : "bin", ea.apf ? 'a' : '-',
                    ea.progctl ? 'p' : '-', ea.noshareas ? 's' : '-',
                    ea.sharelib ? 'l' : '-', ea.raw);
    return 0;
}

/** @brief `zsys abend <code>` -- decode 12-bit hex MVS system abend code. */
static int cmd_abend(const zash_host_api *api, const char *arg) {
    const char *p = (arg[0] == 'S' || arg[0] == 's') ? arg + 1 : arg;
    char *end = nullptr;
    errno = 0;
    unsigned long v = strtoul(p, &end, 16);
    if (errno || !end || *end != '\0' || v > 0xFFFu) {
        api->warn("zsys abend: invalid 12-bit hex code '%s'", arg);
        return 2;
    }
    uint16_t code = (uint16_t)v;
    api->out_printf("S%03X: %s\n", (unsigned)code, zsys_abend_desc(code));
    return 0;
}

/** @brief `zsys errno2 <hex>` -- split and classify 32-bit z/OS errno2. */
static int cmd_errno2(const zash_host_api *api, const char *arg) {
    char *end = nullptr;
    errno = 0;
    unsigned long v = strtoul(arg, &end, 16);
    if (errno || !end || *end != '\0' || v > 0xFFFFFFFFu) {
        api->warn("zsys errno2: invalid 32-bit hex code '%s'", arg);
        return 2;
    }
    zsys_errno2_info info;
    zsys_errno2_decode((uint32_t)v, &info);
    api->out_printf("0x%08" PRIX32 " mod=0x%04X rsn=0x%04X (%s)\n", (uint32_t)v,
                    (unsigned)info.mod_id, (unsigned)info.rsn, info.component);
    return 0;
}

/** @brief `zsys subsys` -- active MVS subsystems from SSCT chain. */
static int cmd_subsys(const zash_host_api *api) {
    zsubsys_list l;
    if (!zsubsys_read(&l)) {
        api->warn("zsys subsys: unavailable on this platform");
        return 1;
    }
    for (int i = 0; i < l.nsub; i++) {
        const zsubsys *s = &l.sub[i];
        api->out_printf("%-4s ssct=%08" PRIX32 " ssvt=%08" PRIX32 "%s\n",
                        s->name, s->ssct, s->ssvt,
                        s->primary ? " (primary)" : "");
    }
    return 0;
}

/** @brief `zsys lnklst` -- active LNKLST datasets from CVTLLTA. */
static int cmd_lnklst(const zash_host_api *api) {
    zlnklst l;
    if (!zlnklst_read(&l)) {
        api->warn("zsys lnklst: unavailable on this platform");
        return 1;
    }
    for (int i = 0; i < l.ndsn; i++)
        api->out_printf("%s\n", l.dsn[i]);
    return 0;
}

/** @brief `zsys apf` -- APF-authorized datasets from CSVAPF. */
static int cmd_apf(const zash_host_api *api) {
    zapf_list l;
    if (!zapf_read(&l)) {
        api->warn("zsys apf: unavailable on this platform");
        return 1;
    }
    for (int i = 0; i < l.nentry; i++)
        api->out_printf("%-6s %s\n", l.entry[i].vol, l.entry[i].dsn);
    return 0;
}

/** @brief `zsys jobs` -- active JES2 jobs via SSI 80. */
static int cmd_jobs(const zash_host_api *api) {
#ifdef __MVS__
    jes_work *w = __malloc31(sizeof *w);
    if (!w) {
        api->warn("zsys jobs: 31-bit allocation failed");
        return 1;
    }
    jes_job_list jl;
    bool ok = jes_list_jobs(w, &jl);
    free(w);
    if (!ok) {
        api->warn("zsys jobs: %s", jl.err);
        return 1;
    }
    for (int i = 0; i < jl.njob; i++) {
        const jes_job *j = &jl.job[i];
        api->out_printf("%-8s %-8s %-8s %-8s %s\n", j->jobid, j->name, j->owner,
                        j->phase, j->rc);
    }
    return 0;
#else
    api->warn("zsys jobs: unavailable on this platform");
    return 1;
#endif
}

/** @brief `zsys rmon [-p]` -- OMVS resource monitor via BPX4RMG. */
static int cmd_rmon(const zash_host_api *api, bool parseable) {
    zsys_rmon r;
    if (!zsys_rmon_read(&r)) {
        api->warn("zsys rmon: %s", strerror(errno));
        return 1;
    }
    if (parseable) {
        api->out_printf("ZSYS_RMON_PROCS=%u\nZSYS_RMON_MAX_PROCS=%u\n"
                        "ZSYS_RMON_UIDS=%u\nZSYS_RMON_MAX_UIDS=%u\n"
                        "ZSYS_RMON_SYSCALLS=%" PRIu32 "\n",
                        (unsigned)r.num_proc, (unsigned)r.max_proc,
                        (unsigned)r.num_uid, (unsigned)r.max_uid, r.syscalls);
        return 0;
    }
    api->out_printf("procs=%u/%u uids=%u/%u syscalls=%" PRIu32 "\n",
                    (unsigned)r.num_proc, (unsigned)r.max_proc,
                    (unsigned)r.num_uid, (unsigned)r.max_uid, r.syscalls);
    return 0;
}

/** @brief `zsys csrsi [-p]` -- CPC/LPAR hardware info via CSRSI. */
static int cmd_csrsi(const zash_host_api *api, bool parseable) {
    zsys_csrsi c;
    if (!zsys_csrsi_read(&c)) {
        api->warn("zsys csrsi: %s", strerror(errno));
        return 1;
    }
    if (parseable) {
        api->out_printf("ZSYS_CPC_MFG=%s\nZSYS_CPC_TYPE=%s\n"
                        "ZSYS_CPC_MODEL=%s\nZSYS_LPAR_NAME=%s\n"
                        "ZSYS_LPAR_CPUS=%u\n",
                        c.manufacturer, c.type, c.model, c.lpar_name,
                        (unsigned)c.lpar_cfg_cpus);
        return 0;
    }
    api->out_printf("%s %s model=%s lpar=%s cpus=%u\n", c.manufacturer, c.type,
                    c.model, c.lpar_name, (unsigned)c.lpar_cfg_cpus);
    return 0;
}

/** @brief `zsys sym <template>` -- MVS system symbol substitution via ASASYMBF.
 */
static int cmd_sym(const zash_host_api *api, const char *tmpl) {
    char out[1024];
    ssize_t n = zsys_sym_subst(tmpl, out, sizeof out);
    if (n < 0) {
        api->warn("zsys sym: %s", strerror(errno));
        return 1;
    }
    api->out_printf("%s\n", out);
    return 0;
}

/** @brief Entry point for the dynamically loaded `zsys` builtin. */
static int builtin_zsys(int argc, char **argv, const zash_host_api *api) {
    if (argc < 2)
        return zsys_usage(api);
    const char *sub = argv[1];
    bool parseable = argc >= 3 && strcmp(argv[2], "-p") == 0;

    if (strcmp(sub, "caps") == 0)
        return cmd_caps(api, parseable);
    if (strcmp(sub, "sys") == 0)
        return cmd_sys(api, parseable);
    if (strcmp(sub, "sec") == 0)
        return cmd_sec(api, parseable);
    if (strcmp(sub, "mem") == 0)
        return cmd_mem(api, parseable);
    if (strcmp(sub, "parmlib") == 0)
        return cmd_parmlib(api);
    if (strcmp(sub, "tiot") == 0)
        return cmd_tiot(api);
    if (strcmp(sub, "stck") == 0)
        return cmd_stck(api);
    if (strcmp(sub, "extattr") == 0) {
        if (argc < 3)
            return zsys_usage(api);
        return cmd_extattr(api, argv[2]);
    }
    if (strcmp(sub, "abend") == 0) {
        if (argc < 3)
            return zsys_usage(api);
        return cmd_abend(api, argv[2]);
    }
    if (strcmp(sub, "errno2") == 0) {
        if (argc < 3)
            return zsys_usage(api);
        return cmd_errno2(api, argv[2]);
    }
    if (strcmp(sub, "subsys") == 0)
        return cmd_subsys(api);
    if (strcmp(sub, "lnklst") == 0)
        return cmd_lnklst(api);
    if (strcmp(sub, "apf") == 0)
        return cmd_apf(api);
    if (strcmp(sub, "jobs") == 0)
        return cmd_jobs(api);
    if (strcmp(sub, "rmon") == 0)
        return cmd_rmon(api, parseable);
    if (strcmp(sub, "csrsi") == 0)
        return cmd_csrsi(api, parseable);
    if (strcmp(sub, "sym") == 0) {
        if (argc < 3)
            return zsys_usage(api);
        return cmd_sym(api, argv[2]);
    }
    return zsys_usage(api);
}

static const zash_plugin_builtin zsys_builtins[] = {
    {"zsys", builtin_zsys, ZASH_BI_FORK},
};

static const zash_plugin_module zsys_module = {
    .api_version = ZASH_BUILTIN_API_VERSION,
    .module_name = "zsys",
    .builtins = zsys_builtins,
    .count = sizeof zsys_builtins / sizeof zsys_builtins[0],
    .fini = nullptr,
};

/** @brief Plugin registration entry point. */
ZASH_EXPORT const zash_plugin_module *
zash_plugin_register([[maybe_unused]] const zash_host_api *api) {
    return &zsys_module;
}
