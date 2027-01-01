/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Where everything is in the window
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

#define PHONE_KEY_COUNT             12
#define PHONE_NO_KEYBOARD           MAXLONG
/* From the edge of a tab, a row or a field to its text, in 96ths of an inch */
#define PHONE_TEXT_INSET            12

typedef struct _PHONE_VIEW
{
    int Width;
    int Height;
    int Caption;                        /* Height of the title bar */
    UINT Dpi;
    LONG Keyboard;                      /* Upper edge of the on-screen keyboard, or PHONE_NO_KEYBOARD */
    BOOLEAN Calls;                      /* Else the messages */
    BOOLEAN Detail;                     /* A narrow window shows the right side in place of the list */
    BOOLEAN NewMessage;
    BOOLEAN Conversation;
    BOOLEAN State;                      /* There is something to say about the message */
    BOOLEAN InCall;
    BOOLEAN Ringing;                    /* The call waits for an answer */
    BOOLEAN Tones;                      /* The other side of the call can hear the keys */
} PHONE_VIEW, *PPHONE_VIEW;

/* An empty rectangle means that the part is not there */
typedef struct _PHONE_PLACES
{
    BOOLEAN Wide;
    RECT Tabs[2];
    RECT Status;
    RECT CallBar;                       /* Leads back to a call from elsewhere */
    RECT ListTitle;
    RECT ListAction;
    RECT Search;
    RECT List;                          /* Its scroll bar and that of the thread are in the padding */
    RECT Pane;                          /* All of the right side */
    RECT Back;
    RECT Title;
    RECT TitleAction;
    RECT To;
    RECT Delete;
    RECT Thread;
    RECT SendState;
    RECT Text;
    RECT Send;
    RECT Number;
    RECT Keys[PHONE_KEY_COUNT];
    RECT Call;
    RECT CallNumber;
    RECT CallState;
    RECT Tones;                         /* The keys pressed during the call */
    RECT Answer;
    RECT Mute;
    RECT End;
} PHONE_PLACES, *PPHONE_PLACES;

VOID
PhoneArrange(
    _In_ const PHONE_VIEW *View,
    _Out_ PPHONE_PLACES Places);
