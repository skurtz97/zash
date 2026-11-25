* tiny31.s: exit 0 with no LE and no C library, so the 31-bit
* start-up cost of bare metal is measured on its own.  Comments stop
* before column 72: HLASM wants the continue column blank.
TINY31   CSECT
TINY31   AMODE 31
TINY31   RMODE 31
         SR    15,15              return code 0
         SVC   3                  EXIT
         END   TINY31
