#ifndef VDIPB_H
#define VDIPB_H 1

/* Caller-local storage. The library ABI uses the standard GEM WORD array. */
/* VDI control parameters */
typedef struct
{
    WORD code;
    WORD nptsin;
    WORD nptsout;
    WORD nintin;
    WORD nintout;
    WORD subcode;
    WORD handle;
    void *ptr1;
    void *ptr2;
} VDICONTROL;

typedef struct
{
   VDICONTROL *contrl;  /* Pointer to contrl array */
   WORD  *intin;     /* Pointer to intin array  */
   WORD  *ptsin;     /* Pointer to ptsin array  */
   WORD  *intout;    /* Pointer to intout array */
   WORD  *ptsout;    /* Pointer to ptsout array */
} VDIPB;

#endif /* VDIPB_H */
