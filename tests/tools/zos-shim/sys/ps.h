/**
 * @file sys/ps.h
 * @brief Minimal z/OS <sys/ps.h> shim for `lua build.lua zos-lint` on Linux.
 */
#ifndef ZASH_ZOS_SHIM_SYS_PS_H
#define ZASH_ZOS_SHIM_SYS_PS_H

struct _OptnIndicators {
    unsigned int _OptnForkCopy : 1, _OptnSysPlex : 1, _OptnAutoCvt : 1;
};

struct _OptnParmMemMVS {
    char _OptnParmMemP[6];
    char _OptnParmMemS[2];
};

struct _Optn {
    unsigned int _OptnMaxProcSys;
    unsigned int _OptnChildMax;
    unsigned int _OptnMaxFileProc;
    int _OptnMAXThreads;
    unsigned int _OptnMaxASSize;
    struct _OptnIndicators OptnI;
    struct _OptnParmMemMVS OptnPM;
};

struct _Optn *__get_system_settings(void);

#endif
