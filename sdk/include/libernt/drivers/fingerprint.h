/*
 * PROJECT:     LiberNT Drivers
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests to a fingerprint sensor that matches and keeps the fingers itself
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define FINGER_LIMIT               5

/* BEGIN, then captures with an enroll purpose until Remaining is 0, then COMMIT or DISCARD */
#define IOCTL_FINGER_BEGIN_ENROLL  BIO_CTL_CODE(0x801)
#define IOCTL_FINGER_COMMIT_ENROLL BIO_CTL_CODE(0x802)
#define IOCTL_FINGER_DISCARD_ENROLL BIO_CTL_CODE(0x803)
#define IOCTL_FINGER_LIST          BIO_CTL_CODE(0x804)
#define IOCTL_FINGER_DELETE        BIO_CTL_CODE(0x805)

/* The vendor block of a captured sample */
typedef struct _FINGER_SAMPLE
{
    ULONG Size;
    ULONG Enrolling;
    ULONG Template;     /* the finger that matched, or 0 */
    ULONG Remaining;    /* touches still missing */
    LONG Result;
} FINGER_SAMPLE, *PFINGER_SAMPLE;

typedef struct _FINGER_TEMPLATE
{
    ULONG Template;
} FINGER_TEMPLATE, *PFINGER_TEMPLATE;

typedef struct _FINGER_TEMPLATES
{
    ULONG Count;
    ULONG Templates[FINGER_LIMIT];
} FINGER_TEMPLATES, *PFINGER_TEMPLATES;
