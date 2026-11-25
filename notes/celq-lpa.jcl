//CELQLPA  JOB (ACCT),'CELQ TO DYNAMIC LPA',CLASS=A,MSGCLASS=X,REGION=0M
//*
//* Run notes/celq-lpa.rexx in batch: put the 64-bit C runtime in the
//* dynamic LPA after an IPL.  Change SYSEXEC to the PDS holding CELQLPA
//* (fixed 80, EBCDIC) and submit from an id that may issue SETPROG.
//*
//* The same result without SDSF, from a z/OS shell:
//*   opercmd "SETPROG LPA,ADD,MODNAME=(CELQDCPP,CELQDEST,CELQDMNP,
//*     CELQDSNF,CELQIOTD,CELQLIB,CELQMCHK,CELQV004),DSNAME=CEE.SCEERUN2"
//*
//TSOBATCH EXEC PGM=IKJEFT01,DYNAMNBR=20
//SYSEXEC  DD DISP=SHR,DSN=SKURTZ.REXX
//SYSTSPRT DD SYSOUT=*
//SYSTSIN  DD *
  EXEC 'SKURTZ.REXX(CELQLPA)' EXEC
/*
