//ZASHCIS  JOB STK,'ZASH CI SETUP',CLASS=A,MSGCLASS=X
//* Define ZASHCI, the account the z/OS CI runner logs in as
//* (ci/zos/README.md).  Run once, by a RACF administrator.  Change
//* OWNER, DFLTGRP and the user catalog to suit the system.
//*
//* PROTECTED (NOPASSWORD): it logs in with an ssh key only.  No
//* SPECIAL or OPERATIONS: it runs code from this repository.  READ on
//* BPX.SRV.ZASHTST lets the RACF tests su -s to the unprivileged
//* ZASHTST, as they do from a developer's account.  Its data sets
//* (the tests make ZASHCI.ZASHTEST.*) go in a user catalog, and only
//* it may use them.  HOME is under /u, not /tmp, which on z/OS is
//* memory: CI keeps its checkout in ~/tmp/zash-ci.  BPX.SRV.ZASHCI
//* lets whoever is permitted to it su -s to ZASHCI, to set up its
//* home (ci/zos/README.md).
//* PROCUSERMAX: under the system's MAXPROCUSER the tests run out of
//* processes (EDC5112I, reason JRMaxChild).
//*
//RACF     EXEC PGM=IKJEFT01
//SYSTSPRT DD SYSOUT=*
//SYSTSIN  DD *
 ADDUSER ZASHCI NAME('ZASH CI') OWNER(SKURTZ) DFLTGRP(ZASHGRP) +
   NOPASSWORD OMVS(AUTOUID HOME('/u/zashci') PROGRAM('/bin/sh') +
   PROCUSERMAX(250))
 PERMIT BPX.SRV.ZASHTST CLASS(SURROGAT) ID(ZASHCI) ACCESS(READ)
 SETROPTS RACLIST(SURROGAT) REFRESH
 ADDSD 'ZASHCI.**' OWNER(ZASHCI) UACC(NONE)
 RDEFINE SURROGAT BPX.SRV.ZASHCI UACC(NONE) OWNER(SKURTZ)
 SETROPTS RACLIST(SURROGAT) REFRESH
 LU ZASHCI OMVS
/*
//ALIAS    EXEC PGM=IDCAMS,COND=(4,LT)
//SYSPRINT DD SYSOUT=*
//SYSIN    DD *
  DEFINE ALIAS (NAME(ZASHCI) RELATE(UCAT.CBT.TSOD))
/*
