/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests event sinks of thread managers on several threads at once
 * COPYRIGHT:   Copyright 2026 LiberNT
 */

#include "precomp.h"

#define THREADS 4
#define ROUNDS 5000
#define SINKS 8

class CFocusSink : public ITfThreadMgrEventSink
{
public:
    LONG m_cRefs = 1;

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (riid != IID_IUnknown && riid != IID_ITfThreadMgrEventSink)
        {
            *ppv = NULL;
            return E_NOINTERFACE;
        }
        *ppv = this;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRefs); }
    STDMETHODIMP_(ULONG) Release() override { return InterlockedDecrement(&m_cRefs); }

    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr *) override { return S_OK; }
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr *) override { return S_OK; }
    STDMETHODIMP OnSetFocus(ITfDocumentMgr *, ITfDocumentMgr *) override { return S_OK; }
    STDMETHODIMP OnPushContext(ITfContext *) override { return S_OK; }
    STDMETHODIMP OnPopContext(ITfContext *) override { return S_OK; }
};

struct THREAD_RESULT
{
    HRESULT hrCreate;
    ULONG cAdviseFailed;
    ULONG cUnadviseFailed;
    ULONG cWrongRefs;
};

static HANDLE s_hStart;

static DWORD WINAPI SinkThread(LPVOID Parameter)
{
    THREAD_RESULT *pResult = (THREAD_RESULT *)Parameter;
    CFocusSink Sinks[SINKS];
    ITfThreadMgr *pThreadMgr = NULL;
    ITfSource *pSource = NULL;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    pResult->hrCreate = CoCreateInstance(CLSID_TF_ThreadMgr, NULL, CLSCTX_INPROC_SERVER, IID_ITfThreadMgr, (void **)&pThreadMgr);
    if (SUCCEEDED(pResult->hrCreate))
        pResult->hrCreate = pThreadMgr->QueryInterface(IID_ITfSource, (void **)&pSource);
    WaitForSingleObject(s_hStart, INFINITE);

    for (ULONG Round = 0; pSource && Round < ROUNDS; ++Round)
    {
        DWORD Cookies[SINKS];

        for (ULONG i = 0; i < SINKS; ++i)
        {
            Cookies[i] = TF_INVALID_COOKIE;
            if (pSource->AdviseSink(IID_ITfThreadMgrEventSink, &Sinks[i], &Cookies[i]) != S_OK)
                ++pResult->cAdviseFailed;
        }
        for (ULONG i = 0; i < SINKS; ++i)
        {
            if (pSource->UnadviseSink(Cookies[i]) != S_OK)
                ++pResult->cUnadviseFailed;
            if (Sinks[i].m_cRefs != 1)
                ++pResult->cWrongRefs;
        }
        if (pResult->cAdviseFailed || pResult->cUnadviseFailed || pResult->cWrongRefs)
            break;
    }

    if (pSource)
        pSource->Release();
    if (pThreadMgr)
        pThreadMgr->Release();
    CoUninitialize();
    return 0;
}

START_TEST(sinkthreads)
{
    THREAD_RESULT Results[THREADS] = {};
    HANDLE hThreads[THREADS];

    s_hStart = CreateEventW(NULL, TRUE, FALSE, NULL);
    for (ULONG i = 0; i < THREADS; ++i)
        hThreads[i] = CreateThread(NULL, 0, SinkThread, &Results[i], 0, NULL);
    SetEvent(s_hStart);

    for (ULONG i = 0; i < THREADS; ++i)
    {
        ok(WaitForSingleObject(hThreads[i], 60000) == WAIT_OBJECT_0, "Thread %lu did not end\n", i);
        ok(Results[i].hrCreate == S_OK, "Thread %lu: got 0x%08lx\n", i, Results[i].hrCreate);
        ok(!Results[i].cAdviseFailed, "Thread %lu: %lu sinks were refused\n", i, Results[i].cAdviseFailed);
        ok(!Results[i].cUnadviseFailed, "Thread %lu: %lu cookies were unknown\n", i, Results[i].cUnadviseFailed);
        ok(!Results[i].cWrongRefs, "Thread %lu: %lu sinks were not released\n", i, Results[i].cWrongRefs);
        CloseHandle(hThreads[i]);
    }
    CloseHandle(s_hStart);
}
