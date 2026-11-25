* tiny64.s: exit 0 with no LE and no C library, so the 64-bit
* start-up cost of bare metal is measured on its own.  Comments stop
* before column 72: HLASM wants the continue column blank.
TINY64   CSECT
TINY64   AMODE 64
TINY64   RMODE 64
         SR    15,15              return code 0
         SVC   3                  EXIT
         END   TINY64
