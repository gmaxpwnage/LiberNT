/*
 * PROJECT:     LiberNT Phone
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Notifications of messages and calls
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <roapi.h>
#include <winstring.h>
#define WIDL_using_Windows_Data_Xml_Dom
#include <windows.data.xml.dom.h>
#define WIDL_using_Windows_UI_Notifications
#include <windows.ui.notifications.h>
#include <notificationactivationcallback.h>
#include <wchar.h>
#include <libernt/debug.h>
#include "toastxml.h"
#include "notify.h"

#define APP_ID                      L"LiberNT.Phone"
#define ACTIVATOR_ID                L"{2B6E1C5D-8E0B-4E53-9C5C-6F3A6D0F7A11}"

DEFINE_GUID(CLSID_PhoneActivator, 0x2b6e1c5d, 0x8e0b, 0x4e53, 0x9c, 0x5c, 0x6f, 0x3a, 0x6d, 0x0f, 0x7a, 0x11);

static PNOTIFY_ROUTINE NotifyRoutine;
static DWORD Cookie;

static
HRESULT
STDMETHODCALLTYPE
ActivatorQueryInterface(
    INotificationActivationCallback *This,
    REFIID Id,
    void **Object)
{
    *Object = NULL;
    if (!IsEqualGUID(Id, &IID_IUnknown) && !IsEqualGUID(Id, &IID_INotificationActivationCallback))
        return E_NOINTERFACE;
    *Object = This;
    return S_OK;
}

/* The objects of this file live as long as the program */
static
ULONG
STDMETHODCALLTYPE
ActivatorReference(
    INotificationActivationCallback *This)
{
    UNREFERENCED_PARAMETER(This);
    return 1;
}

static
HRESULT
STDMETHODCALLTYPE
ActivatorActivate(
    INotificationActivationCallback *This,
    LPCWSTR AppId,
    LPCWSTR Arguments,
    const NOTIFICATION_USER_INPUT_DATA *Data,
    ULONG Count)
{
    PCWSTR Number, Text = L"";
    TOAST_ACTION Action;
    ULONG Index;

    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(AppId);
    if (!Arguments || !ToastReadArguments(Arguments, &Action, &Number))
        return E_INVALIDARG;
    for (Index = 0; Data && Index < Count; ++Index)
    {
        if (Data[Index].Key && Data[Index].Value && !wcscmp(Data[Index].Key, L"text"))
            Text = Data[Index].Value;
    }
    NotifyRoutine(Action, Number, Text);
    return S_OK;
}

static INotificationActivationCallbackVtbl ActivatorTable =
{
    ActivatorQueryInterface,
    ActivatorReference,
    ActivatorReference,
    ActivatorActivate
};
static INotificationActivationCallback Activator = { &ActivatorTable };

static
HRESULT
STDMETHODCALLTYPE
FactoryQueryInterface(
    IClassFactory *This,
    REFIID Id,
    void **Object)
{
    *Object = NULL;
    if (!IsEqualGUID(Id, &IID_IUnknown) && !IsEqualGUID(Id, &IID_IClassFactory))
        return E_NOINTERFACE;
    *Object = This;
    return S_OK;
}

static
ULONG
STDMETHODCALLTYPE
FactoryReference(
    IClassFactory *This)
{
    UNREFERENCED_PARAMETER(This);
    return 1;
}

static
HRESULT
STDMETHODCALLTYPE
FactoryCreateInstance(
    IClassFactory *This,
    IUnknown *Outer,
    REFIID Id,
    void **Object)
{
    UNREFERENCED_PARAMETER(This);
    *Object = NULL;
    return Outer ? CLASS_E_NOAGGREGATION : ActivatorQueryInterface(&Activator, Id, Object);
}

static
HRESULT
STDMETHODCALLTYPE
FactoryLockServer(
    IClassFactory *This,
    BOOL Lock)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Lock);
    return S_OK;
}

static IClassFactoryVtbl FactoryTable =
{
    FactoryQueryInterface,
    FactoryReference,
    FactoryReference,
    FactoryCreateInstance,
    FactoryLockServer
};
static IClassFactory Factory = { &FactoryTable };

static
VOID
SetText(
    _In_z_ PCWSTR Key,
    _In_opt_z_ PCWSTR Name,
    _In_z_ PCWSTR Value)
{
    DWORD Error = RegSetKeyValueW(HKEY_CURRENT_USER, Key, Name, REG_SZ, Value, (DWORD)(wcslen(Value) + 1) * sizeof(WCHAR));

    if (Error)
        DPRINT1("phone: %S is not registered: %lu\n", Key, Error);
}

VOID
NotifyStart(
    _In_z_ PCWSTR Name,
    _In_ PNOTIFY_ROUTINE Routine)
{
    WCHAR Path[MAX_PATH], Line[MAX_PATH + 32];
    HRESULT Result;
    DWORD Length;

    NotifyRoutine = Routine;
    Length = GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    if (Length && Length < ARRAYSIZE(Path))
    {
        swprintf(Line, ARRAYSIZE(Line), L"\"%ls\" -ToastActivated", Path);
        SetText(L"Software\\Classes\\CLSID\\" ACTIVATOR_ID L"\\LocalServer32", NULL, Line);
    }
    SetText(L"Software\\Classes\\AppUserModelId\\" APP_ID, L"DisplayName", Name);
    SetText(L"Software\\Classes\\AppUserModelId\\" APP_ID, L"CustomActivator", ACTIVATOR_ID);
    Result = CoRegisterClassObject(&CLSID_PhoneActivator, (IUnknown *)&Factory, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE, &Cookie);
    if (FAILED(Result))
        DPRINT1("phone: the buttons of notifications will not work: %lx\n", Result);
}

VOID
NotifyStop(VOID)
{
    if (Cookie)
        CoRevokeClassObject(Cookie);
    Cookie = 0;
}

static
HRESULT
GetStatics(
    _In_z_ PCWSTR Class,
    _In_ REFIID Id,
    _Outptr_ void **Object)
{
    HSTRING_HEADER Header;
    HSTRING Name;
    HRESULT Result;

    *Object = NULL;
    Result = WindowsCreateStringReference(Class, (UINT32)wcslen(Class), &Header, &Name);
    return FAILED(Result) ? Result : RoGetActivationFactory(Name, Id, Object);
}

static
HRESULT
LoadDocument(
    _In_z_ PCWSTR Xml,
    _Outptr_ IXmlDocument **Document)
{
    PCWSTR Class = RuntimeClass_Windows_Data_Xml_Dom_XmlDocument;
    IInspectable *Instance;
    HSTRING_HEADER Header;
    IXmlDocumentIO *Loader;
    HSTRING Text;
    HRESULT Result;

    *Document = NULL;
    Result = WindowsCreateStringReference(Class, (UINT32)wcslen(Class), &Header, &Text);
    if (SUCCEEDED(Result))
        Result = RoActivateInstance(Text, &Instance);
    if (FAILED(Result))
        return Result;
    Result = IInspectable_QueryInterface(Instance, &IID_IXmlDocumentIO, (void **)&Loader);
    if (SUCCEEDED(Result))
    {
        Result = WindowsCreateStringReference(Xml, (UINT32)wcslen(Xml), &Header, &Text);
        if (SUCCEEDED(Result))
            Result = IXmlDocumentIO_LoadXml(Loader, Text);
        IXmlDocumentIO_Release(Loader);
    }
    if (SUCCEEDED(Result))
        Result = IInspectable_QueryInterface(Instance, &IID_IXmlDocument, (void **)Document);
    IInspectable_Release(Instance);
    return Result;
}

static
HRESULT
CreateToast(
    _In_z_ PCWSTR Group,
    _In_z_ PCWSTR Tag,
    _In_z_ PCWSTR Xml,
    _Outptr_ IToastNotification **Toast)
{
    IToastNotificationFactory *Maker;
    IToastNotification2 *Named;
    IXmlDocument *Document;
    HSTRING_HEADER Header;
    HRESULT Result;
    HSTRING Text;

    *Toast = NULL;
    Result = LoadDocument(Xml, &Document);
    if (FAILED(Result))
        return Result;
    Result = GetStatics(RuntimeClass_Windows_UI_Notifications_ToastNotification, &IID_IToastNotificationFactory, (void **)&Maker);
    if (SUCCEEDED(Result))
    {
        Result = IToastNotificationFactory_CreateToastNotification(Maker, Document, Toast);
        IToastNotificationFactory_Release(Maker);
    }
    IXmlDocument_Release(Document);
    if (FAILED(Result))
        return Result;
    Result = IToastNotification_QueryInterface(*Toast, &IID_IToastNotification2, (void **)&Named);
    if (SUCCEEDED(Result))
    {
        WindowsCreateStringReference(Tag, (UINT32)wcslen(Tag), &Header, &Text);
        Result = IToastNotification2_put_Tag(Named, Text);
        WindowsCreateStringReference(Group, (UINT32)wcslen(Group), &Header, &Text);
        if (SUCCEEDED(Result))
            Result = IToastNotification2_put_Group(Named, Text);
        IToastNotification2_Release(Named);
    }
    if (FAILED(Result))
    {
        IToastNotification_Release(*Toast);
        *Toast = NULL;
    }
    return Result;
}

BOOL
NotifyShow(
    _In_z_ PCWSTR Group,
    _In_z_ PCWSTR Tag,
    _In_z_ PCWSTR Xml)
{
    NotificationSetting Setting = NotificationSetting_Enabled;
    IToastNotificationManagerStatics *Manager;
    IToastNotifier *Notifier;
    IToastNotification *Toast;
    HSTRING_HEADER Header;
    HRESULT Result;
    HSTRING Id;

    Result = GetStatics(RuntimeClass_Windows_UI_Notifications_ToastNotificationManager, &IID_IToastNotificationManagerStatics, (void **)&Manager);
    if (SUCCEEDED(Result))
    {
        WindowsCreateStringReference(APP_ID, ARRAYSIZE(APP_ID) - 1, &Header, &Id);
        Result = IToastNotificationManagerStatics_CreateToastNotifierWithId(Manager, Id, &Notifier);
        IToastNotificationManagerStatics_Release(Manager);
    }
    if (SUCCEEDED(Result))
    {
        /* Not known before the first notification of the program */
        if (FAILED(IToastNotifier_get_Setting(Notifier, &Setting)))
            Setting = NotificationSetting_Enabled;
        if (Setting == NotificationSetting_Enabled)
        {
            Result = CreateToast(Group, Tag, Xml, &Toast);
            if (SUCCEEDED(Result))
            {
                Result = IToastNotifier_Show(Notifier, Toast);
                IToastNotification_Release(Toast);
            }
        }
        IToastNotifier_Release(Notifier);
    }
    if (FAILED(Result))
        DPRINT1("phone: no notification: %lx\n", Result);
    return SUCCEEDED(Result) && Setting == NotificationSetting_Enabled;
}

VOID
NotifyRemove(
    _In_z_ PCWSTR Group)
{
    IToastNotificationManagerStatics2 *Manager;
    IToastNotificationHistory *Center;
    HSTRING_HEADER Headers[2];
    HSTRING Name, Id;

    if (FAILED(GetStatics(RuntimeClass_Windows_UI_Notifications_ToastNotificationManager, &IID_IToastNotificationManagerStatics2, (void **)&Manager)))
        return;
    if (SUCCEEDED(IToastNotificationManagerStatics2_get_History(Manager, &Center)))
    {
        WindowsCreateStringReference(Group, (UINT32)wcslen(Group), &Headers[0], &Name);
        WindowsCreateStringReference(APP_ID, ARRAYSIZE(APP_ID) - 1, &Headers[1], &Id);
        IToastNotificationHistory_RemoveGroupWithId(Center, Name, Id);
        IToastNotificationHistory_Release(Center);
    }
    IToastNotificationManagerStatics2_Release(Manager);
}
