/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Contents of the notifications, and what the buttons in them ask for
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#pragma once

/* Enough for a number and a text of TOAST_TEXT_LENGTH with every character escaped */
#define TOAST_XML_LENGTH            4096
#define TOAST_TEXT_LENGTH           250

typedef enum _TOAST_ACTION
{
    ToastOpen,                          /* The conversation with a number */
    ToastReply,
    ToastRead,
    ToastCalls,                         /* The list of the calls */
    ToastAnswer,                        /* The call that rings */
    ToastDecline,
    ToastActionCount
} TOAST_ACTION;

/* Reply and Send can be NULL, for a sender that has no number */
VOID
ToastMessageXml(
    _In_z_ PCWSTR Number,
    _In_z_ PCWSTR Text,
    _In_opt_z_ PCWSTR Reply,
    _In_opt_z_ PCWSTR Send,
    _In_z_ PCWSTR MarkRead,
    _Out_writes_z_(TOAST_XML_LENGTH) PWSTR Xml);

/* Stays and rings until the program removes it or a button is pressed */
VOID
ToastCallXml(
    _In_z_ PCWSTR Number,
    _In_z_ PCWSTR Text,
    _In_z_ PCWSTR Answer,
    _In_z_ PCWSTR Decline,
    _Out_writes_z_(TOAST_XML_LENGTH) PWSTR Xml);

/* A title and a line. Argument is the number for the action. */
VOID
ToastPlainXml(
    _In_z_ PCWSTR Title,
    _In_z_ PCWSTR Text,
    _In_ TOAST_ACTION Action,
    _In_z_ PCWSTR Argument,
    _Out_writes_z_(TOAST_XML_LENGTH) PWSTR Xml);

/* Returns FALSE if the arguments are not from here. Number points into them. */
BOOLEAN
ToastReadArguments(
    _In_z_ PCWSTR Arguments,
    _Out_ TOAST_ACTION *Action,
    _Outptr_ PCWSTR *Number);
