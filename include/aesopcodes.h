/*
 * aesopcodes.h - GEM AES operation numbers
 *
 * Copyright (C) 2019-2022 The EmuTOS development team
 *
 * This file is distributed under the GPL, version 2 or at your
 * option any later version.  See doc/license.txt for details.
 */

#ifndef AESOPCODES_H
#define AESOPCODES_H

/*
 * AES opcodes
 */
/* Application Manager */
#define APPL_INIT       10
#define APPL_READ       11
#define APPL_WRITE      12
#define APPL_FIND       13
#define APPL_TPLAY      14
#define APPL_TRECORD    15
#define APPL_YIELD      17      /* PC-GEM function */
#define APPL_EXIT       19
#define APPL_GETINFO     130

/* Event Manager */
#define EVNT_KEYBD      20
#define EVNT_BUTTON     21
#define EVNT_MOUSE      22
#define EVNT_MESAG      23
#define EVNT_TIMER      24
#define EVNT_MULTI      25
#define EVNT_DCLICK     26

/* Menu Manager */
#define MENU_BAR        30
#define MENU_ICHECK     31
#define MENU_IENABLE    32
#define MENU_TNORMAL    33
#define MENU_TEXT       34
#define MENU_REGISTER   35
#define MENU_POPUP      36      /* AES 3.30 function */
#define MENU_ATTACH     37      /* AES 3.30 function */
#define MENU_ISTART     38      /* AES 3.30 function */
#define MENU_SETTINGS   39      /* AES 3.30 function */

/* Object Manager */
#define OBJC_ADD        40
#define OBJC_DELETE     41
#define OBJC_DRAW       42
#define OBJC_FIND       43
#define OBJC_OFFSET     44
#define OBJC_ORDER      45
#define OBJC_EDIT       46
#define OBJC_CHANGE     47
#define OBJC_SYSVAR     48      /* AES 3.40 function */

/* Form Manager */
#define FORM_DO         50
#define FORM_DIAL       51
#define FORM_ALERT      52
#define FORM_ERROR      53
#define FORM_CENTER     54
#define FORM_KEYBD      55
#define FORM_BUTTON     56

/* Graphics Manager */
#define GRAF_RUBBOX     70
#define GRAF_DRAGBOX    71
#define GRAF_MBOX       72
#define GRAF_GROWBOX    73
#define GRAF_SHRINKBOX  74
#define GRAF_WATCHBOX   75
#define GRAF_SLIDEBOX   76
#define GRAF_HANDLE     77
#define GRAF_MOUSE      78
#define GRAF_MKSTATE    79

/* Scrap Manager */
#define SCRP_READ       80
#define SCRP_WRITE      81
#define SCRP_CLEAR      82      /* PC-GEM function */

/* File Selector Manager */
#define FNTS_CREATE        180
#define FNTS_DELETE        181
#define FNTS_OPEN          182
#define FNTS_CLOSE         183
#define FNTS_GET           184
#define FNTS_SET_OP        185
#define FNTS_EVNT          186
#define FNTS_DO            187

#define FSLX_OPEN          190
#define FSLX_CLOSE         191
#define FSLX_GETNXTFILE    192
#define FSLX_EVNT          193
#define FSLX_DO            194
#define FSLX_SET_FLAGS     195
#define FSEL_INPUT      90
#define FSEL_EXINPUT    91

/* Window Manager */
#define WIND_CREATE     100
#define WIND_OPEN       101
#define WIND_CLOSE      102
#define WIND_DELETE     103
#define WIND_GET        104
#define WIND_SET        105
#define WIND_FIND       106
#define WIND_UPDATE     107
#define WIND_CALC       108
#define WIND_NEW        109

/* Resource Manager */
#define RSRC_LOAD       110
#define RSRC_FREE       111
#define RSRC_GADDR      112
#define RSRC_SADDR      113
#define RSRC_OBFIX      114

/* Shell Manager */
#define SHEL_READ       120
#define SHEL_WRITE      121
#define SHEL_GET        122
#define SHEL_PUT        123
#define SHEL_FIND       124
#define SHEL_ENVRN      125
#define SHEL_RDEF       126     /* PC-GEM function */
#define SHEL_WDEF       127     /* PC-GEM function */

#endif
