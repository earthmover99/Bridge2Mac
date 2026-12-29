#include <xmmintrin.h>
// Standalone VST2 audition host. One process per session, no microphone or file
// input.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <math.h>
#include "vst2.h"
#include "x87.h"

enum
{
	N = 512,
	RATE = 48000,
	BUFS = 6,
	CH = 64
};

static HWND				win;
static AEffect			*fx;
static VstTimeInfo		clockInfo;
static HWAVEOUT			device;
static WAVEHDR			headers[BUFS];
static short			pcm[BUFS][N * 2];
static float			inputs[CH][N], outputs[CH][N], *in[CH], *out[CH];
static volatile LONG	trigger, stopRequested;
static int				remaining, ticks, closing, ready, busy, rendered, editor, nextBuffer,
	underruns;
static HANDLE			wakeAudio, worker;
static DWORD			workerId;
static VstTimeInfo		uiClock;
static const DWORD		style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
	WS_MINIMIZEBOX | WS_CLIPCHILDREN;

static void	resize(int w, int h)
{
	if (!win || w < 1 || h < 1 || w > 16384 || h > 16384)
		return;
	RECT	r = {0, 0, w, h};
	AdjustWindowRect(&r, style, TRUE);
	SetWindowPos(win, NULL, 0, 0, r.right - r.left, r.bottom - r.top,
		SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static intptr_t VSTCALL	host(
	AEffect *a, int op, int i, intptr_t v, void *ptr, float opt)
{
	(void)a;
	(void)opt;
	switch (op)
	{
		case audioMasterVersion:
			return 2400;
		case audioMasterGetSampleRate:
			return RATE;
		case audioMasterGetBlockSize:
			return N;
		case audioMasterGetTime:
			return (intptr_t)(GetCurrentThreadId() == workerId ? &clockInfo
				: &uiClock);
		case audioMasterGetCurrentProcessLevel:
			return GetCurrentThreadId() == workerId ? 2 : 1;
		case audioMasterGetVendorString:
		case audioMasterGetProductString:
			if (ptr)
				strcpy(ptr, "PontVST");
			return 1;
		case audioMasterGetVendorVersion:
			return 1;
		case audioMasterSizeWindow:
			if (win)
				PostMessageW(win, WM_APP + 1, i, v);
			return !!win;
		case audioMasterCanDo:
			return ptr &&
				(!strcmp(ptr, "sizeWindow") || !strcmp(ptr, "sendVstEvents") ||
					!strcmp(ptr, "sendVstMidiEvent"));
		default:
			return 0;
	}
}

static intptr_t	call(int op, intptr_t value, void *p)
{
	return fx->dispatcher(fx, op, 0, value, p, 0);
}

static void	midi(int on)
{
	VstMidiEvent	m = {0};
	m.type = kVstMidiType;
	m.byteSize = sizeof m;
	m.midiData[0] = on ? 0x90 : 0x80;
	m.midiData[1] = 60;
	m.midiData[2] = on ? 85 : 0;
	VstEvents	ev = {0};
	ev.numEvents = 1;
	ev.events[0] = (VstEvent *)&m;
	call(effProcessEvents, 0, &ev);
}

static void	pump(void)
{
	if (!device)
		return;
	if (rendered >= BUFS &&
		!(headers[(nextBuffer + BUFS - 1) % BUFS].dwFlags & WHDR_INQUEUE))
		underruns++;
	for (int kbuf = 0;
		kbuf < BUFS && !InterlockedCompareExchange(&stopRequested, 0, 0);
		kbuf++)
	{
		int		j = nextBuffer;
		WAVEHDR	*h = &headers[j];
		if (h->dwFlags & WHDR_INQUEUE)
			break;
		if (InterlockedExchange(&trigger, 0))
		{
			if (remaining)
				midi(0);
			midi(1);
			remaining = 55;
		}
		else if (remaining && --remaining == 0)
			midi(0);
		int	channels = fx->numOutputs;
		if (channels < 1 || channels > CH || fx->numInputs > CH)
			return;
		memset(outputs, 0, (size_t)channels * sizeof outputs[0]);
		ProcessProc	process = (fx->flags & effFlagsCanReplacing) &&
				fx->processReplacing
			? fx->processReplacing
			: fx->process;
		if (!process)
			process = fx->processReplacing;
		unsigned csr = _mm_getcsr();
		_mm_setcsr(csr | 0x8040u);
		if (process)
			process(fx, in, out, N);
		_mm_setcsr(csr);
		clockInfo.samplePos += N;
		for (int k = 0; k < N * 2; k++)
		{
			float	s = outputs[fx->numOutputs > 1 ? k % 2 : 0][k / 2];
			if (!isfinite(s))
				s = 0.f;
			pcm[j][k] = (short)(8192.f * (s > 1.f ? 1.f : s < -1.f ? -1.f : s));
		}
		if (waveOutWrite(device, h, sizeof *h) != MMSYSERR_NOERROR)
			break;
		rendered++;
		nextBuffer = (j + 1) % BUFS;
	}
}

// Render only when a buffer is available. UI stalls must not delay audio.
// le son tourne tout seul de son coté, comme ca si la fenetre rame le son
// craque pas
static DWORD WINAPI	renderThread(LPVOID unused)
{
	(void)unused;
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
	while (!InterlockedCompareExchange(&stopRequested, 0, 0))
	{
		pump();
		if (WaitForSingleObject(wakeAudio, 100) == WAIT_FAILED)
			break;
	}
	if (remaining)
		midi(0);
	return 0;
}

static void	stopAudio(void)
{
	if (!device)
		return;
	waveOutReset(device);
	for (int i = 0; i < BUFS; i++)
		if (headers[i].dwFlags & WHDR_PREPARED)
			waveOutUnprepareHeader(device, &headers[i], sizeof(WAVEHDR));
	waveOutClose(device);
	device = NULL;
}

static void	startAudio(void)
{
	WAVEFORMATEX	fmt = {WAVE_FORMAT_PCM, 2, RATE, RATE * 4, 4, 16, 0};
	wakeAudio = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (!wakeAudio)
		return;
	if (waveOutOpen(&device, WAVE_MAPPER, &fmt, (DWORD_PTR)wakeAudio, 0,
			CALLBACK_EVENT) != MMSYSERR_NOERROR)
	{
		device = NULL;
		return;
	}
	for (int j = 0; j < BUFS; j++)
	{
		headers[j].lpData = (LPSTR)pcm[j];
		headers[j].dwBufferLength = sizeof pcm[j];
		if (waveOutPrepareHeader(device, &headers[j], sizeof(WAVEHDR)) !=
			MMSYSERR_NOERROR)
		{
			stopAudio();
			return;
		}
	}
}

static LRESULT CALLBACK	wnd(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
		case WM_APP + 1:
			resize((int)wp, (int)lp);
			return 0;
		case WM_COMMAND:
			if (LOWORD(wp) == 101)
				InterlockedExchange(&trigger, 1);
			return 0;
		case WM_CLOSE:
			closing = 1;
			PostQuitMessage(0);
			return 0;
		case WM_TIMER:
			if (!ready || busy || closing)
				return 0;
			busy = 1;
			ticks++;
			if (editor && !IsIconic(win))
				call(effEditIdle, 0, NULL);
			busy = 0;
			return 0;
	}
	return DefWindowProcW(w, msg, wp, lp);
}

int	wmain(int argc, wchar_t **argv)
{
	if (argc < 2)
		return 10;
	int	smoke = argc == 3 && !wcscmp(argv[2], L"--smoke");
	clockInfo.sampleRate = RATE;
	clockInfo.tempo = 120;
	clockInfo.timeSigNumerator = 4;
	clockInfo.timeSigDenominator = 4;
	clockInfo.flags = (1 << 10) | (1 << 13);
	uiClock = clockInfo;
	for (int i = 0; i < CH; i++)
	{
		in[i] = inputs[i];
		out[i] = outputs[i];
	}
	HMODULE	mod = LoadLibraryExW(argv[1], NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!mod)
	{
		fprintf(stderr, "LoadLibrary %lu\n", GetLastError());
		return 11;
	}
	X87Stats	xs;
	x87_accelerate(mod, &xs);
	typedef AEffect *(VSTCALL * Entry)(AudioMasterCallback);
	Entry	entry = (Entry)(void *)GetProcAddress(mod, "VSTPluginMain");
	if (!entry)
		entry = (Entry)(void *)GetProcAddress(mod, "main");
	if (!entry)
		return 12;
	fx = entry(host);
	if (!fx || fx->magic != kEffectMagic || !fx->dispatcher)
		return 13;
	call(effOpen, 0, NULL);
	fx->dispatcher(fx, effSetSampleRate, 0, 0, NULL, RATE);
	call(effSetBlockSize, N, NULL);
	if (fx->numInputs > CH || fx->numOutputs > CH || fx->numOutputs < 1)
	{
		call(effClose, 0, NULL);
		return 14;
	}
	call(effMainsChanged, 1, NULL);
	call(effStartProcess, 0, NULL);
	HINSTANCE	inst = GetModuleHandleW(NULL);
	WNDCLASSW	cls = {0};
	cls.lpfnWndProc = wnd;
	cls.hInstance = inst;
	cls.lpszClassName = L"PontPreview";
	cls.hCursor = LoadCursor(NULL, IDC_ARROW);
	cls.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
	RegisterClassW(&cls);
	HMENU	menu = CreateMenu();
	startAudio();
	AppendMenuW(menu, device ? MF_STRING : MF_GRAYED, 101,
		device ? L"Jouer une note (Do)" : L"Sortie audio indisponible");
	const wchar_t	*base = wcsrchr(argv[1], L'\\');
	wchar_t			title[1024];
	swprintf(title, 1024, L"%ls", base ? base + 1 : argv[1]);
	win = CreateWindowW(cls.lpszClassName, title, style, CW_USEDEFAULT,
		CW_USEDEFAULT, 480, 180, NULL, menu, inst, NULL);
	if (!win)
		return 15;
	if (fx->flags & effFlagsHasEditor)
	{
		ERect	*r = NULL;
		call(effEditGetRect, 0, &r);
		if (r)
			resize(r->right - r->left, r->bottom - r->top);
		editor = call(effEditOpen, 0, win) != 0 ||
			GetWindow(win, GW_CHILD) != NULL;
		r = NULL;
		call(effEditGetRect, 0, &r);
		if (r)
			resize(r->right - r->left, r->bottom - r->top);
	}
	if (!editor)
		CreateWindowW(L"STATIC",
			L"Le plug-in est chargé sans interface graphique.",
			WS_CHILD | WS_VISIBLE, 18, 24, 430, 48, win, NULL, inst, NULL);
	ShowWindow(win, SW_SHOW);
	SetForegroundWindow(win);
	if (device)
	{
		worker = CreateThread(NULL, 0, renderThread, NULL, 0, &workerId);
		if (!worker)
		{
			stopAudio();
			EnableMenuItem(menu, 101, MF_BYCOMMAND | MF_GRAYED);
		}
	}
	ready = 1;
	SetTimer(win, 1, 50, NULL);
	MSG		msg;
	DWORD	start = GetTickCount();
	while (!closing && GetMessageW(&msg, NULL, 0, 0) > 0)
	{
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
		if (smoke && GetTickCount() - start > 1200)
			PostMessageW(win, WM_CLOSE, 0, 0);
	}
	ready = 0;
	KillTimer(win, 1);
	if (worker)
	{
		InterlockedExchange(&stopRequested, 1);
		SetEvent(wakeAudio);
		// Keep servicing synchronous window messages while the audio thread
		// exits.
		while (MsgWaitForMultipleObjects(1, &worker, FALSE, 3000,
			QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
			PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
		if (WaitForSingleObject(worker, 0) != WAIT_OBJECT_0)
			ExitProcess(17);
		CloseHandle(worker);
	}
	stopAudio();
	if (wakeAudio)
		CloseHandle(wakeAudio);
	if (editor)
		call(effEditClose, 0, NULL);
	call(effStopProcess, 0, NULL);
	call(effMainsChanged, 0, NULL);
	call(effClose, 0, NULL);
	DestroyWindow(win);
	printf("editor=%d ticks=%d audio=%d underruns=%d\n", editor, ticks,
		rendered, underruns);
	return smoke && (!editor || ticks < 2 || rendered < 7) ? 16 : 0;
}
