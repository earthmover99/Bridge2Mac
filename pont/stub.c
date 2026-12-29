// stub.c : le pont. pour le logiciel c un plugin VST2 normal (AEffect), mais le
// vrai plugin tourne dans le lecteur. compilé de 3 facons :
//   DLL windows 64 bits : copié en <plugin>_x64.dll a coté dun plugin 32 bits,
//   le lance dans vst2bridge-host32.exe
//   DLL windows 32 bits : copié en <plugin>_x86.dll a coté dun plugin 64 bits,
//   le lance dans vst2bridge-host64.exe
//   linux / mac : mis dans le CLAP (clap.c, <plugin>.clap), lance le plugin 32
//   ou 64 bits dans le bon lecteur avec wine. on entre par vb_stub_main() au
//   lieu de VSTPluginMain
// windows : le logiciel charge le pont comme nimporte quel VST2. le pont trouve
// le vrai plugin avec son propre nom (syxg50_x64.dll -> syxg50.dll dans le meme
// dossier), lance le lecteur et fait tout passer par la memoire partagée
// (protocol.h). les reponses du plugin reviennent pareil. les logiciels qui
// connaissent le pont peuvent ouvrir un plugin dans son dossier avec
// VST2BridgeCreateA/W.
// les signaux (events et mutex sur windows, connexions locales, fichier partagé
// et verrou ailleurs) sont dans les deux blocs plus bas. le reste (appels,
// donnees, son) est pareil partout
#ifndef _WIN32
	#define _GNU_SOURCE
#endif
#include "plat.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#ifdef _WIN32
	#include <wchar.h>
	#include "vst2bridge.h"
#endif
#ifndef _WIN32
	#include <errno.h>
	#include <fcntl.h>
	#include <limits.h>
	#include <poll.h>
	#include <signal.h>
	#include <spawn.h>
	#include <sys/mman.h>
	#include <sys/socket.h>
	#include <sys/stat.h>
	#include <sys/wait.h>
	#include <netinet/in.h>
	#include <netinet/tcp.h>
	#include <arpa/inet.h>
	#include <unistd.h>
	#include <sched.h>
	#ifdef __APPLE__
		#include <crt_externs.h>
		#include <dlfcn.h>
		#define environ (*_NSGetEnviron())
	#else
extern char	**environ;
	#endif
#endif
#include "vst2.h"
#include "protocol.h"
#include "marshal.h"

// les signaux
enum
{
	S_READY,
	S_MAIN_H,
	S_MAIN_S,
	S_MAIN_V,
	S_AUDIO_H,
	S_AUDIO_S,
	S_AUX_H,
	S_AUX_S,
	S_N
};

typedef struct
{
	// toujours en premier : le AEffect* du logiciel c aussi le Inst*
	AEffect				fx;
	AudioMasterCallback	master;
	VbShared			*sh;
	volatile int32_t	dead, stopping, loading;
	// le thread du pont qui est dans lappel en cours sur le canal main
	volatile vb_tid		main_tid;
	// le dernier thread qui a fait du son : ses appels passent par le canal
	// audio
	volatile vb_tid		process_tid;
	vb_mutex			audio_cs, ev_cs;
#ifdef _WIN32
	HANDLE	proc, job, map, mutex, sig[S_N];
	HANDLE	srv_thread, aux_thread;
	char	prefix[64];
	// sur le thread de linterface du logiciel : c la quon change la taille de
	// la fenetre
	HWND	msgwnd;
#else
	pid_t		pid;
	// les connexions M, V, A, X (voir protocol.h)
	int			fd[4], shm_fd, threads;
	pthread_t	srv_thread, aux_thread;
	char		shm_path[PATH_MAX], token[24];
	int			direct;
	// les signaux du son par la memoire partagée (protocol.h)
	uint32_t	seen;
#endif
	ERect		rect;
	uint8_t		*chunk;
	size_t		chunk_cap;
	uint8_t		*spk[2];
	size_t		spk_cap[2];
	// les evenements de effProcessEvents attendent ici le prochain bloc
	uint32_t	n_ev, sysex_n;
	VbEvent		ev[VB_MAXEVENTS_TO_PLUGIN];
	uint8_t		sysex[VB_SYSEX_MAX];
	char		error[256];
} Inst;

typedef struct
{
	int32_t		kind, op, index, flags;
	int64_t		value;
	float		opt;
	const void	*in;
	uint32_t	in_len;	// les donnees de la demande
	void		*out;
	uint32_t	out_cap;	// la ou va la reponse
	uint32_t	out_len;
	int64_t		ret;
	float		ret_opt;
} Req;

typedef struct
{	// la place pour un paquet trop gros pour un appel
	void	*view;
	size_t	n;
#ifdef _WIN32
	char	name[MAX_PATH];
	HANDLE	m;
#else
	char	name[PATH_MAX > 260 ? PATH_MAX : 260];
	int		fd;
#endif
} Chunk;

static void	serve_master(Inst *p, VbFrame *f, int on_server);
static int	call_main(Inst *p, Req *r);
static void	serve_loop(Inst *p, VbChan *ch, int in, int reply, int on_server);
static volatile int32_t	g_counter;

typedef struct
{
#ifdef _WIN32
	wchar_t	plugin[MAX_PATH], helper[MAX_PATH], working_dir[MAX_PATH];
#else
	const char	*dir;
	const char	*stem;
#endif
} StartPaths;

#ifdef _WIN32
// ==== windows : objets nommés

	#ifdef _WIN64
		#define VB_SUFFIX L"_x64"
		#define VB_HELPER L"vst2bridge-host32.exe"
	#else
		#define VB_SUFFIX L"_x86"
		#define VB_HELPER L"vst2bridge-host64.exe"
	#endif
	#define VB_SIZEWINDOW_MSG (WM_APP + 1)

static HMODULE		g_self;
static const char	*const g_sig_names[S_N] = {VB_OBJ_READY, VB_OBJ_MAIN_H,
	VB_OBJ_MAIN_S, VB_OBJ_MAIN_V, VB_OBJ_AUDIO_H, VB_OBJ_AUDIO_S, VB_OBJ_AUX_H,
	VB_OBJ_AUX_S};

static void	log_error(const StartPaths *paths, const char *m)
{
	wchar_t	file[MAX_PATH + 32];
	DWORD	n = GetTempPathW(MAX_PATH, file);
	if (!n || n >= MAX_PATH)
		return;
	wcscpy(file + n, L"vst2bridge.log");
	FILE	*fp = _wfopen(file, L"a");
	if (fp)
	{
		char	name[MAX_PATH * 3];
		int		converted = WideCharToMultiByte(
			CP_UTF8, 0, paths->plugin, -1, name, sizeof name, 0, 0);
		fprintf(fp, "%s: %s\n", converted ? name : "VST2Bridge", m);
		fclose(fp);
	}
}

static int	file_exists(const wchar_t *f)
{
	DWORD	a = GetFileAttributesW(f);
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static void	sig_send(Inst *p, int s)
{
	SetEvent(p->sig[s]);
}

// attend le signal s, et repond aux messages des fenetres pendant ce temps
// (pump). 0 = le lecteur est plus la
static int	chan_wait(Inst *p, int s, int pump)
{
	HANDLE	w[2] = {p->sig[s], p->proc};
	for (;;)
	{
		DWORD	r = pump
			? MsgWaitForMultipleObjects(2, w, FALSE, INFINITE, QS_SENDMESSAGE)
			: WaitForMultipleObjects(2, w, FALSE, INFINITE);
		if (r == WAIT_OBJECT_0)
			return !p->dead;
		if (r == WAIT_OBJECT_0 + 2)
		{
			MSG	m;
			PeekMessageW(&m, 0, 0, 0, PM_NOREMOVE);
			continue;
		}	// fait passer les messages envoyés
		vb_xchg(&p->dead, 1);
		return 0;
	}
}

static int	lock_main(Inst *p)
{
	HANDLE	w[2] = {p->mutex, p->proc};
	for (;;)
	{
		DWORD	r = MsgWaitForMultipleObjects(
			2, w, FALSE, INFINITE, QS_SENDMESSAGE);
		if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED_0)
			return 1;
		if (r == WAIT_OBJECT_0 + 2)
		{
			MSG	m;
			PeekMessageW(&m, 0, 0, 0, PM_NOREMOVE);
			continue;
		}
		vb_xchg(&p->dead, 1);
		return 0;
	}
}

static void	unlock_main(Inst *p)
{
	ReleaseMutex(p->mutex);
}

static LRESULT CALLBACK	msg_proc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
	if (m == VB_SIZEWINDOW_MSG)
	{
		Inst	*p = (Inst *)GetWindowLongPtrW(w, GWLP_USERDATA);
		return p ? (LRESULT)p->master(&p->fx, audioMasterSizeWindow,
			(int32_t)wp, (intptr_t)lp, 0, 0)
			: 0;
	}
	return DefWindowProcW(w, m, wp, lp);
}

static void	make_msgwnd(Inst *p)
{
	static int	registered;
	if (p->msgwnd)
		return;
	if (!registered)
	{
		WNDCLASSW	wc;
		memset(&wc, 0, sizeof wc);
		wc.lpfnWndProc = msg_proc;
		wc.hInstance = g_self;
		wc.lpszClassName = L"VST2BridgeMsg";
		RegisterClassW(&wc);
		registered = 1;
	}
	p->msgwnd = CreateWindowExW(
		0, L"VST2BridgeMsg", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, 0, g_self, 0);
	if (p->msgwnd)
		SetWindowLongPtrW(p->msgwnd, GWLP_USERDATA, (LONG_PTR)p);
}

// le plugin veut changer la taille de sa fenetre (thread serveur) : on le fait
// sur le thread de linterface, c la que les logiciels lattendent
static intptr_t	size_window(Inst *p, AEffect *fx, VbFrame *f, int on_server)
{
	if (!on_server || !p->msgwnd)
		return p->master(fx, f->op, f->index, (intptr_t)f->value, 0, f->opt);
	DWORD_PTR	res = 0;
	DWORD		gui = GetWindowThreadProcessId(p->msgwnd, 0);
	vb_tid		prev = p->main_tid;
	// les appels du logiciel pendant ce temps simbriquent dans celui la
	p->main_tid = gui;
	if (!SendMessageTimeoutW(p->msgwnd, VB_SIZEWINDOW_MSG, (WPARAM)f->index,
			(LPARAM)f->value, SMTO_NORMAL, 5000, &res))
		res = 0;
	p->main_tid = prev;
	return (intptr_t)res;
}

static DWORD WINAPI	server_thread(LPVOID a)
{
	Inst	*p = (Inst *)a;
	serve_loop(p, &p->sh->main, S_MAIN_V, S_MAIN_H, 1);
	return 0;
}

static DWORD WINAPI	aux_thread(LPVOID a)
{
	Inst	*p = (Inst *)a;
	serve_loop(p, &p->sh->aux, S_AUX_S, S_AUX_H, 0);
	return 0;
}

static int	plat_start(Inst *p, const StartPaths *paths)
{
	wchar_t	cmd[4 * MAX_PATH], wpfx[64];
	if (!file_exists(paths->plugin))
	{
		snprintf(p->error, sizeof p->error, "plugin DLL not found");
		return 0;
	}
	if (!file_exists(paths->helper))
	{
		snprintf(p->error, sizeof p->error, "%ls not found next to the bridge",
			VB_HELPER);
		return 0;
	}

	snprintf(p->prefix, sizeof p->prefix, "Local\\V2B%lu_%ld_",
		GetCurrentProcessId(), (long)vb_inc(&g_counter));
	MultiByteToWideChar(CP_ACP, 0, p->prefix, -1, wpfx, 64);
	char	nm[128];
	#define OBJ(sfx) (snprintf(nm, sizeof nm, "%s%s", p->prefix, sfx), nm)
	p->map = CreateFileMappingA(INVALID_HANDLE_VALUE, 0, PAGE_READWRITE, 0,
		(DWORD)sizeof(VbShared), OBJ(VB_OBJ_MAP));
	p->mutex = CreateMutexA(0, FALSE, OBJ(VB_OBJ_MUTEX));
	int	ok = p->map && p->mutex;
	for (int s = 0; s < S_N; s++)
	{
		p->sig[s] = CreateEventA(0, FALSE, FALSE, OBJ(g_sig_names[s]));
		ok = ok && p->sig[s];
	}
	#undef OBJ
	if (!ok)
	{
		snprintf(p->error, sizeof p->error,
			"cannot create shared objects (error %lu)", GetLastError());
		return 0;
	}
	p->sh = (VbShared *)MapViewOfFile(p->map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
	if (!p->sh)
	{
		snprintf(p->error, sizeof p->error, "cannot map shared memory");
		return 0;
	}
	p->sh->magic = VB_MAGIC;
	p->sh->version = VB_VERSION;

	// les plugins "shell" demandent lequel de leurs plugins ouvrir pendant
	// quils se creent, le lecteur repond avec ca
	int32_t	shell_id = p->master
		? (int32_t)p->master(0, audioMasterCurrentId, 0, 0, 0, 0)
		: 0;
	_snwprintf(cmd, 4 * MAX_PATH, L"\"%ls\" \"%ls\" %ls %ld %lu", paths->helper,
		paths->plugin, wpfx, (long)shell_id, GetCurrentProcessId());

	// le lecteur se ferme avec le logiciel, meme si il crash
	p->job = CreateJobObjectW(0, 0);
	if (p->job)
	{
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION	li;
		memset(&li, 0, sizeof li);
		li.BasicLimitInformation.LimitFlags =
			JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(
			p->job, JobObjectExtendedLimitInformation, &li, sizeof li);
	}
	STARTUPINFOW		si;
	PROCESS_INFORMATION	pi;
	memset(&si, 0, sizeof si);
	si.cb = sizeof si;
	if (!CreateProcessW(paths->helper, cmd, 0, 0, FALSE,
			CREATE_NO_WINDOW | CREATE_BREAKAWAY_FROM_JOB | CREATE_SUSPENDED, 0,
			paths->working_dir, &si, &pi) &&
		!CreateProcessW(paths->helper, cmd, 0, 0, FALSE,
			CREATE_NO_WINDOW | CREATE_SUSPENDED, 0, paths->working_dir, &si,
			&pi))
	{
		snprintf(p->error, sizeof p->error, "cannot start %ls (error %lu)",
			VB_HELPER, GetLastError());
		return 0;
	}
	if (p->job)
		AssignProcessToJobObject(p->job, pi.hProcess);
	p->proc = pi.hProcess;
	p->srv_thread = CreateThread(0, 0, server_thread, p, 0, 0);
	p->aux_thread = CreateThread(0, 0, aux_thread, p, 0, 0);
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);

	HANDLE	w[2] = {p->sig[S_READY], p->proc};
	// avec des gros packs de sons ca peut etre long a charger
	DWORD	r = WaitForMultipleObjects(2, w, FALSE, 120000);
	if (r != WAIT_OBJECT_0)
	{
		snprintf(p->error, sizeof p->error,
			r == WAIT_OBJECT_0 + 1 ? "the helper ended while loading the plugin"
			: "the plugin took too long to load");
		return 0;
	}
	return 1;
}

static void	plat_stop(Inst *p)
{
	if (p->proc && !p->dead && p->sh && p->sh->ok)
	{
		Req	r;
		memset(&r, 0, sizeof r);
		r.kind = VB_K_QUIT;
		call_main(p, &r);
		if (WaitForSingleObject(p->proc, 5000) != WAIT_OBJECT_0)
			TerminateProcess(p->proc, 0);
	}
	else if (p->proc)
		TerminateProcess(p->proc, 0);
	vb_xchg(&p->stopping, 1);
	vb_xchg(&p->dead, 1);
	if (p->sig[S_MAIN_V])
		SetEvent(p->sig[S_MAIN_V]);
	if (p->sig[S_AUX_S])
		SetEvent(p->sig[S_AUX_S]);
	if (p->srv_thread)
	{
		WaitForSingleObject(p->srv_thread, 3000);
		CloseHandle(p->srv_thread);
	}
	if (p->aux_thread)
	{
		WaitForSingleObject(p->aux_thread, 3000);
		CloseHandle(p->aux_thread);
	}
	if (p->sh)
		UnmapViewOfFile(p->sh);
	HANDLE	*h[] = {&p->proc, &p->job, &p->map, &p->mutex};
	for (size_t i = 0; i < sizeof h / sizeof *h; i++)
		if (*h[i])
		{
			CloseHandle(*h[i]);
			*h[i] = 0;
		}
	for (int s = 0; s < S_N; s++)
		if (p->sig[s])
		{
			CloseHandle(p->sig[s]);
			p->sig[s] = 0;
		}
	p->sh = 0;
	if (p->msgwnd)
	{
		SetWindowLongPtrW(p->msgwnd, GWLP_USERDATA, 0);
		if (GetWindowThreadProcessId(p->msgwnd, 0) == GetCurrentThreadId())
			DestroyWindow(p->msgwnd);
		else
			PostMessageW(p->msgwnd, WM_CLOSE, 0, 0);
		p->msgwnd = 0;
	}
}

static int	chunk_map(Inst *p, size_t n, Chunk *c)
{
	snprintf(c->name, sizeof c->name, "%s%s%ld", p->prefix, VB_OBJ_CHUNK,
		(long)vb_inc(&g_counter));
	c->n = n;
	c->m = CreateFileMappingA(INVALID_HANDLE_VALUE, 0, PAGE_READWRITE,
		(DWORD)((uint64_t)n >> 32), (DWORD)n, c->name);
	c->view = c->m ? MapViewOfFile(c->m, FILE_MAP_ALL_ACCESS, 0, 0, 0) : 0;
	if (c->m && !c->view)
	{
		CloseHandle(c->m);
		c->m = 0;
	}
	return c->view != 0;
}

static void	chunk_unmap(Chunk *c)
{
	UnmapViewOfFile(c->view);
	CloseHandle(c->m);
}

#else
// ==== linux / mac : wine, connexions, un fichier partagé

static const int	g_sig_fd[S_N] = {0, 0, 0, 1, 2, 2, 3, 3};	// M M M V A A X X
	#ifdef __APPLE__
		// a la place on met SO_NOSIGPIPE sur les connexions
		#define SEND_FLAGS 0
	#else
		// si le lecteur est plus la faut pas que SIGPIPE tue le logiciel
		#define SEND_FLAGS MSG_NOSIGNAL
	#endif

static void	log_error(const StartPaths *paths, const char *m)
{
	const char	*t = getenv("TMPDIR");
	char		f[PATH_MAX];
	snprintf(f, sizeof f, "%s/vst2bridge.log", t && *t ? t : "/tmp");
	FILE	*fp = fopen(f, "a");
	if (fp)
	{
		fprintf(fp, "%s.clap: %s\n", paths->stem, m);
		fclose(fp);
	}
}

// chez nous <plugin>.clap/Contents/Resources/pont.conf dit ou est tout (UTF-8,
// une ligne cle=valeur) :
//   dll=<plugin>  helpers=<dossier des deux lecteurs>  wine=<wine>
//   prefix=<environnement windows>
// sans ce fichier ca marche comme le pont dorigine (plugin et lecteurs a coté
// du CLAP)
typedef struct
{
	int		on;
	char	dll[PATH_MAX], helpers[PATH_MAX], wine[PATH_MAX], prefix[PATH_MAX];
} PontConf;

static void	pont_read(PontConf *c, const StartPaths *paths)
{
	char	f[PATH_MAX + 64], line[PATH_MAX + 32];
	memset(c, 0, sizeof *c);
	snprintf(f, sizeof f, "%s/%s.clap/Contents/Resources/pont.conf", paths->dir,
		paths->stem);
	FILE	*fp = fopen(f, "r");
	if (!fp)
		return;
	while (fgets(line, sizeof line, fp))
	{
		line[strcspn(line, "\r\n")] = 0;
		char	*v = strchr(line, '=');
		if (!v)
			continue;
		*v++ = 0;
		char	*d = !strcmp(line, "dll") ? c->dll
			: !strcmp(line, "helpers") ? c->helpers
			: !strcmp(line, "wine")    ? c->wine
			: !strcmp(line, "prefix")  ? c->prefix
			: 0;
		if (d)
			snprintf(d, PATH_MAX, "%s", v);
	}
	fclose(fp);
	c->on = c->dll[0] && c->helpers[0] && c->wine[0] && c->prefix[0];
}

// les fichiers partagés dans le disque C (ya pas de disque Z)
static char	g_pont_tmp[PATH_MAX];

static int	file_exists(const char *f)
{
	struct stat	st;
	return stat(f, &st) == 0 && S_ISREG(st.st_mode);
}

// attendre direct sur la memoire partagée (macOS 14.4 ou plus), 0 si le systeme
// sait pas faire
static int	(*g_wait)(void *, uint64_t, size_t, uint32_t, uint32_t, uint64_t);
static int	(*g_wake)(void *, size_t, uint32_t);

static int	direct_ok(void)
{
	#ifdef __APPLE__
	*(void **)&g_wait = dlsym(
		RTLD_DEFAULT, "os_sync_wait_on_address_with_timeout");
	*(void **)&g_wake = dlsym(RTLD_DEFAULT, "os_sync_wake_by_address_any");
	#endif
	return g_wait && g_wake;
}

static void	sig_send(Inst *p, int s)
{
	if (p->direct && s == S_AUDIO_H)
	{
		vb_inc(&p->sh->audio.lock);
		g_wake((void *)&p->sh->audio.lock, 4, 1);
		return;
	}
	char	b = 1;
	ssize_t	n = send(p->fd[g_sig_fd[s]], &b, 1, SEND_FLAGS);
	(void)n;
}

// un octet sur la connexion du signal s. 0 = le lecteur est plus la (connexion
// fermée)
static int	chan_wait(Inst *p, int s, int pump)
{
	(void)pump;
	char	b;
	if (p->direct && s == S_AUDIO_S)
	{
		while ((uint32_t)vb_load(&p->sh->audio.owner) == p->seen)
		{
			g_wait(
				(void *)&p->sh->audio.owner, p->seen, 4, 1, 32, 100000000ull);
			if ((uint32_t)vb_load(&p->sh->audio.owner) != p->seen)
				break;
			if (vb_load(&p->dead) ||
				recv(p->fd[2], &b, 1, MSG_PEEK | MSG_DONTWAIT) == 0)
			{
				vb_xchg(&p->dead, 1);
				return 0;
			}	// le lecteur est plus la
		}
		p->seen++;
		return !vb_load(&p->dead);
	}
	for (;;)
	{
		ssize_t	n = recv(p->fd[g_sig_fd[s]], &b, 1, 0);
		if (n == 1)
			return !vb_load(&p->dead);
		if (n < 0 && errno == EINTR)
			continue;
		vb_xchg(&p->dead, 1);
		return 0;
	}
}

// le verrou dans la memoire partagée remplace le mutex (on se marche rarement
// dessus)
static int	lock_main(Inst *p)
{
	for (int i = 0;; i++)
	{
		if (vb_cas(&p->sh->main.lock, 0, VB_OWNER_STUB))
			return 1;
		if (p->dead)
			return 0;
		if (i < 50)
			sched_yield();
		else
			usleep(200);
	}
}

static void	unlock_main(Inst *p)
{
	vb_xchg(&p->sh->main.lock, 0);
}

// les logiciels CLAP acceptent gui.request_resize de nimporte quel thread
// (clap.c), donc on passe direct
static intptr_t	size_window(Inst *p, AEffect *fx, VbFrame *f, int on_server)
{
	(void)on_server;
	return p->master(fx, f->op, f->index, (intptr_t)f->value, 0, f->opt);
}

static void	*server_thread(void *a)
{
	Inst	*p = (Inst *)a;
	serve_loop(p, &p->sh->main, S_MAIN_V, S_MAIN_H, 1);
	return 0;
}

static void	*aux_thread(void *a)
{
	Inst	*p = (Inst *)a;
	serve_loop(p, &p->sh->aux, S_AUX_S, S_AUX_H, 0);
	return 0;
}

static void	tune_socket(int fd)
{
	int	one = 1;
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
	#ifdef SO_NOSIGPIPE
	setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
	#endif
	fcntl(fd, F_SETFD, FD_CLOEXEC);
}

static int	helper_gone(Inst *p)
{
	if (p->pid > 0 && waitpid(p->pid, 0, WNOHANG) == p->pid)
		p->pid = 0;
	return p->pid <= 0;
}

// ou est wine : VB_WINE, sinon les dossiers habituels (sur mac le PATH des
// logiciels est court), sinon le PATH
static const char	*find_wine(void)
{
	const char	*e = getenv("VB_WINE");
	if (e && *e)
		return e;
	#ifdef __APPLE__
	static const char	*cand[] = {"/opt/homebrew/bin/wine",
		"/usr/local/bin/wine", "/opt/homebrew/bin/wine64",
		"/usr/local/bin/wine64",
		"/Applications/Wine Stable.app/Contents/Resources/wine/bin/wine",
		"/Applications/Wine Staging.app/Contents/Resources/wine/bin/wine",
		"/Applications/Wine Devel.app/Contents/Resources/wine/bin/wine",
		"/Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin/wine",
		0};
	for (int i = 0; cand[i]; i++)
		if (access(cand[i], X_OK) == 0)
			return cand[i];
	#endif
	return "wine";
}

// 32 ou 64, lu dans le DLL windows (0 : c pas un DLL x86 / x64)
static int	pe_bits(const char *f)
{
	unsigned char	h[64], m[6];
	FILE			*fp = fopen(f, "rb");
	if (!fp)
		return 0;
	int	bits = 0;
	if (fread(h, 1, 64, fp) == 64 && h[0] == 'M' && h[1] == 'Z')
	{
		long	pe = (long)(h[60] | h[61] << 8 | h[62] << 16 |
			(unsigned)h[63] << 24);
		if (pe > 0 && fseek(fp, pe, SEEK_SET) == 0 && fread(m, 1, 6, fp) == 6 &&
			!memcmp(m, "PE\0\0", 4))
		{
			unsigned mach = m[4] | m[5] << 8;
			bits = mach == 0x014C ? 32 : mach == 0x8664 ? 64 : 0;
		}
	}
	fclose(fp);
	return bits;
}

static const char	*shm_dir(char *buf, size_t n)
{
	if (g_pont_tmp[0])
	{
		snprintf(buf, n, "%s", g_pont_tmp);
		return buf;
	}
	#ifdef __APPLE__
	const char	*t = getenv("TMPDIR");
	if (!t || !*t || !realpath(t, buf))
		snprintf(buf, n, "/tmp");
	return buf;
	#else
	(void)n;
	(void)buf;
	return "/dev/shm";	// wine le voit comme un dossier normal (disque Z)
	#endif
}

static int	plat_start(Inst *p, const StartPaths *paths)
{
	char	dll[PATH_MAX], exe[PATH_MAX], t[PATH_MAX + 64], tdir[PATH_MAX];
	for (int i = 0; i < 4; i++)
		p->fd[i] = -1;
	p->shm_fd = -1;
	PontConf	pc;
	char		root[PATH_MAX] = "";
	pont_read(&pc, paths);
	if (pc.on)
	{
		snprintf(t, sizeof t, "%s/drive_c", pc.prefix);
		if (!realpath(t, root))
		{
			snprintf(p->error, sizeof p->error,
				"the Windows environment is missing: open Bridge2Mac");
			return 0;
		}
		snprintf(g_pont_tmp, sizeof g_pont_tmp, "%.900s/pont/tmp", root);
		mkdir(g_pont_tmp, 0700);
	}
	if (pc.on)
		snprintf(t, sizeof t, "%s", pc.dll);
	else
		snprintf(t, sizeof t, "%s/%s.dll", paths->dir, paths->stem);
	if (!file_exists(t) || !realpath(t, dll))
	{
		snprintf(p->error, sizeof p->error,
			"plugin %s.dll not found next to the CLAP", paths->stem);
		return 0;
	}
	int	bits = pe_bits(dll);
	if (!bits)
	{
		snprintf(p->error, sizeof p->error,
			"%s.dll is not a 32-bit or 64-bit Windows plugin", paths->stem);
		return 0;
	}
	const char	*helper = bits == 32 ? "vst2bridge-host32.exe"
									: "vst2bridge-host64.exe";
	snprintf(t, sizeof t, "%s/%s", pc.on ? pc.helpers : paths->dir, helper);
	if (!file_exists(t) || !realpath(t, exe))
	{
		snprintf(
			p->error, sizeof p->error, "%s not found next to the CLAP", helper);
		return 0;
	}

	snprintf(p->shm_path, sizeof p->shm_path, "%.900s/vst2bridge_%d_%d",
		shm_dir(tdir, sizeof tdir), (int)getpid(), (int)vb_inc(&g_counter));
	p->shm_fd = open(p->shm_path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (p->shm_fd < 0 || ftruncate(p->shm_fd, sizeof(VbShared)) != 0)
	{
		snprintf(p->error, sizeof p->error, "cannot create %s", p->shm_path);
		return 0;
	}
	void	*v = mmap(
		0, sizeof(VbShared), PROT_READ | PROT_WRITE, MAP_SHARED, p->shm_fd, 0);
	if (v == MAP_FAILED)
	{
		snprintf(p->error, sizeof p->error, "cannot map shared memory");
		return 0;
	}
	p->sh = (VbShared *)v;
	p->sh->magic = VB_MAGIC;
	p->sh->version = VB_VERSION;
	p->sh->info.direct = pc.on && direct_ok() && !getenv("PONT_SANS_DIRECT");

	unsigned char	rnd[8] = {0};
	int				ur = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (ur >= 0)
	{
		ssize_t	k = read(ur, rnd, sizeof rnd);
		(void)k;
		close(ur);
	}
	for (int i = 0; i < 8; i++)
		snprintf(p->token + 2 * i, 3, "%02x", rnd[i]);

	int	ls = socket(AF_INET, SOCK_STREAM, 0);
	if (ls >= 0)
		tune_socket(ls);
	struct sockaddr_in	a;
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t	al = sizeof a;
	if (ls < 0 || bind(ls, (struct sockaddr *)&a, sizeof a) != 0 ||
		listen(ls, 4) != 0 || getsockname(ls, (struct sockaddr *)&a, &al) != 0)
	{
		snprintf(p->error, sizeof p->error, "cannot open a local socket");
		if (ls >= 0)
			close(ls);
		return 0;
	}

	// wine <lecteur> Z:\chemin\plugin.dll net:<port>:<token>:<fichier partagé>
	// <shell id> 0
	char	wdll[PATH_MAX + 4], arg2[PATH_MAX + 64], sid[24];
	size_t	rl = strlen(root);
	if (rl && !strncmp(dll, root, rl) && dll[rl] == '/')
		snprintf(wdll, sizeof wdll, "C:%s", dll + rl);
	else
		snprintf(wdll, sizeof wdll, "Z:%s", dll);
	for (char *q = wdll; *q; q++)
		if (*q == '/')
			*q = '\\';
	snprintf(arg2, sizeof arg2, "net:%d:%s:%s", ntohs(a.sin_port), p->token,
		p->shm_path);
	int32_t	shell_id = p->master
		? (int32_t)p->master(0, audioMasterCurrentId, 0, 0, 0, 0)
		: 0;
	snprintf(sid, sizeof sid, "%ld", (long)shell_id);
	const char	*wine = pc.on ? pc.wine : find_wine();
	char		*argv[] = {(char *)wine, exe, wdll, arg2, sid, (char *)"0", 0};
	int			ne = 0;
	while (environ[ne])
		ne++;
	char	**envp = (char **)calloc((size_t)ne + 5, sizeof *envp);
	if (!envp)
	{
		close(ls);
		snprintf(p->error, sizeof p->error, "out of memory");
		return 0;
	}
	int		has_dbg = 0, k_ = 0;
	char	e_prefix[PATH_MAX + 16], e_root[PATH_MAX + 16], e_natif[PATH_MAX + 64],
		cwd[PATH_MAX];
	for (int i = 0; i < ne; i++)
	{
		if (pc.on &&
			(!strncmp(environ[i], "WINEPREFIX=", 11) ||
				!strncmp(environ[i], "VB_ROOT=", 8) ||
				!strncmp(environ[i], "DYLD_INSERT_LIBRARIES=", 22)))
			continue;
		envp[k_++] = environ[i];
		if (!strncmp(environ[i], "WINEDEBUG=", 10))
			has_dbg = 1;
	}
	if (!has_dbg)
		envp[k_++] = (char *)"WINEDEBUG=-all";
	snprintf(cwd, sizeof cwd, "%s", pc.on ? dll : paths->dir);
	if (pc.on)
	{
		char	*sl = strrchr(cwd, '/');
		if (sl && sl != cwd)
			*sl = 0;
		snprintf(e_prefix, sizeof e_prefix, "WINEPREFIX=%s", pc.prefix);
		envp[k_++] = e_prefix;
		snprintf(e_root, sizeof e_root, "VB_ROOT=%s", root);
		envp[k_++] = e_root;
		// voir natif.m. si le fichier est pas la ca demarre meme pas
		snprintf(t, sizeof t, "%s/pont-natif.dylib", pc.helpers);
		if (file_exists(t))
		{
			snprintf(e_natif, sizeof e_natif, "DYLD_INSERT_LIBRARIES=%s", t);
			envp[k_++] = e_natif;
		}
	}
	posix_spawn_file_actions_t	fa;
	posix_spawn_file_actions_init(&fa);
	// le plugin trouve ses fichiers a coté de lui
	posix_spawn_file_actions_addchdir_np(&fa, cwd);
	if (!getenv("VB_DEBUG"))
	{
		posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
		posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
		posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
	}
	int	sr = posix_spawnp(&p->pid, wine, &fa, 0, argv, envp);
	posix_spawn_file_actions_destroy(&fa);
	free(envp);
	if (sr != 0)
	{
		p->pid = 0;
		close(ls);
		snprintf(p->error, sizeof p->error, "cannot start Wine (%s): %s", wine,
			strerror(sr));
		return 0;
	}

	// le lecteur se connecte 4 fois (M, V, A, X), a chaque fois avec le token
	// et le type
	for (int i = 0; i < 4; i++)
	{
		struct pollfd	pf = {ls, POLLIN, 0};
		int				waited = 0, got = -1;
		while (waited < 120000)
		{
			if (poll(&pf, 1, 200) > 0)
			{
				got = accept(ls, 0, 0);
				break;
			}
			waited += 200;
			if (helper_gone(p))
				break;
		}
		if (got < 0)
		{
			close(ls);
			snprintf(p->error, sizeof p->error,
				p->pid > 0
					? "Wine did not start the helper in time"
					: "Wine ended without starting the helper (is Wine installed? see VB_WINE and VB_DEBUG in the documentation)");
			return 0;
		}
		char			hello[24] = {0};
		struct pollfd	hp = {got, POLLIN, 0};
		const char		*kinds = "MVAX";
		const char		*k = 0;
		if (poll(&hp, 1, 5000) > 0 && read(got, hello, 17) == 17 &&
			!strncmp(hello, p->token, 16))
			k = strchr(kinds, hello[16]);
		if (!k || !hello[16] || p->fd[k - kinds] >= 0)
		{
			close(got);
			close(ls);
			snprintf(p->error, sizeof p->error, "unexpected connection");
			return 0;
		}
		tune_socket(got);
		p->fd[k - kinds] = got;
	}
	close(ls);
	// le plugin peut appeler le logiciel pendant quil charge (canal main,
	// commencé par le lecteur) : on repond a partir de la
	if (pthread_create(&p->srv_thread, 0, server_thread, p) == 0)
		p->threads |= 1;
	if (pthread_create(&p->aux_thread, 0, aux_thread, p) == 0)
		p->threads |= 2;
	struct pollfd	rp = {p->fd[0], POLLIN, 0};
	for (int waited = 0;; waited += 200)
	{	// "ready" (avec des gros packs de sons ca peut etre long)
		if (poll(&rp, 1, 200) > 0)
		{
			char	b;
			if (recv(p->fd[0], &b, 1, 0) == 1)
				break;
			snprintf(p->error, sizeof p->error,
				"the helper ended while loading the plugin");
			return 0;
		}
		if (waited >= 120000)
		{
			snprintf(
				p->error, sizeof p->error, "the plugin took too long to load");
			return 0;
		}
		if (helper_gone(p))
		{
			snprintf(p->error, sizeof p->error,
				"the helper ended while loading the plugin");
			return 0;
		}
	}
	unlink(p->shm_path);
	p->shm_path[0] = 0;	// c ouvert des deux cotés
	p->seen = (uint32_t)vb_load(&p->sh->audio.owner);
	p->direct = vb_load(&p->sh->info.direct) == 2;
	return 1;
}

static void	plat_stop(Inst *p)
{
	if (p->pid > 0)
	{
		if (!p->dead && p->sh && p->sh->ok)
		{
			Req	r;
			memset(&r, 0, sizeof r);
			r.kind = VB_K_QUIT;
			call_main(p, &r);
			for (int i = 0; i < 50 && !helper_gone(p); i++)
				usleep(100000);
		}
		if (p->pid > 0)
		{
			kill(p->pid, SIGKILL);
			waitpid(p->pid, 0, 0);
			p->pid = 0;
		}
	}
	vb_xchg(&p->stopping, 1);
	vb_xchg(&p->dead, 1);
	// reveille les threads serveurs
	for (int i = 0; i < 4; i++)
		if (p->fd[i] >= 0)
			shutdown(p->fd[i], SHUT_RDWR);
	if (p->threads & 1)
		pthread_join(p->srv_thread, 0);
	if (p->threads & 2)
		pthread_join(p->aux_thread, 0);
	p->threads = 0;
	for (int i = 0; i < 4; i++)
		if (p->fd[i] >= 0)
		{
			close(p->fd[i]);
			p->fd[i] = -1;
		}
	if (p->sh)
		munmap(p->sh, sizeof(VbShared));
	p->sh = 0;
	if (p->shm_fd >= 0)
		close(p->shm_fd);
	p->shm_fd = -1;
	if (p->shm_path[0])
	{
		unlink(p->shm_path);
		p->shm_path[0] = 0;
	}
}

static int	chunk_map(Inst *p, size_t n, Chunk *c)
{
	char	tdir[PATH_MAX];
	snprintf(c->name, sizeof c->name, "%.900s/vst2bridge_%d_%s_c%d",
		shm_dir(tdir, sizeof tdir), (int)getpid(), p->token,
		(int)vb_inc(&g_counter));
	c->n = n;
	c->view = 0;
	c->fd = open(c->name, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (c->fd < 0)
		return 0;
	void	*v = ftruncate(c->fd, (off_t)n) == 0
		? mmap(0, n, PROT_READ | PROT_WRITE, MAP_SHARED, c->fd, 0)
		: MAP_FAILED;
	if (v == MAP_FAILED)
	{
		close(c->fd);
		unlink(c->name);
		return 0;
	}
	c->view = v;
	return 1;
}

static void	chunk_unmap(Chunk *c)
{
	munmap(c->view, c->n);
	close(c->fd);
	unlink(c->name);
}
#endif

// ==== les appels (pareil partout)

static void	sync_info(Inst *p)
{
	const VbInfo	*i = &p->sh->info;
	AEffect			*fx = &p->fx;
	fx->numPrograms = i->numPrograms;
	fx->numParams = i->numParams;
	fx->numInputs = i->numInputs;
	fx->numOutputs = i->numOutputs;
	fx->flags = (i->flags | effFlagsCanReplacing) &
		~(i->has_double ? 0 : effFlagsCanDoubleReplacing);
	fx->initialDelay = i->initialDelay;
	fx->uniqueID = i->uniqueID;
	fx->version = i->version;
	fx->ioRatio = i->ioRatio;
}

// un appel : met r sur ch, envoie le signal `to`, attend la reponse sur `in` et
// repond aux appels du lecteur pendant ce temps
static int	exchange(Inst *p, VbChan *ch, int to, int in, int pump, Req *r)
{
	if (p->dead)
		return 0;
	int	d = ch->depth;
	if (d >= VB_MAXDEPTH || r->in_len > VB_FRAME_DATA)
		return 0;
	VbFrame	*f = &ch->f[d];
	f->kind = r->kind;
	f->op = r->op;
	f->index = r->index;
	f->flags = r->flags;
	f->value = r->value;
	f->opt = r->opt;
	f->ret = 0;
	f->len = r->in_len;
	if (r->in_len)
		memcpy(f->data, r->in, r->in_len);
	ch->depth = d + 1;
	vb_barrier();
	ch->msg = VB_MSG_REQ;
	sig_send(p, to);
	for (;;)
	{
		if (!chan_wait(p, in, pump))
			return 0;
		vb_barrier();
		if (ch->msg == VB_MSG_REPLY && ch->depth == d + 1)
			break;
		// le plugin appelle le logiciel
		if (ch->msg == VB_MSG_REQ && ch->depth > d + 1)
		{
			serve_master(p, &ch->f[ch->depth - 1], 0);
			vb_barrier();
			ch->msg = VB_MSG_REPLY;
			sig_send(p, to);
		}
	}
	sync_info(p);
	r->ret = f->ret;
	r->ret_opt = f->opt;
	r->out_len = f->len < r->out_cap ? f->len : r->out_cap;
	if (r->out && r->out_len)
		memcpy(r->out, f->data, r->out_len);
	ch->depth = d;
	return 1;
}

static int	call_main(Inst *p, Req *r)
{
	VbChan	*ch = &p->sh->main;
	vb_tid	me = vb_self();
	if (p->main_tid == me)	// imbriqué dans un appel de ce thread
		return exchange(p, ch, S_MAIN_H,
			ch->owner == VB_OWNER_HELPER ? S_MAIN_V : S_MAIN_S, 1, r);
	if (!lock_main(p))
		return 0;
	p->main_tid = me;
	ch->owner = VB_OWNER_STUB;
	int	ok = exchange(p, ch, S_MAIN_H, S_MAIN_S, 1, r);
	ch->owner = VB_OWNER_NONE;
	p->main_tid = 0;
	unlock_main(p);
	return ok;
}

static int	call_audio(Inst *p, Req *r)
{
	// le meme thread peut le reprendre pour les appels imbriqués
	vb_lock(&p->audio_cs);
	int	ok = exchange(p, &p->sh->audio, S_AUDIO_H, S_AUDIO_S, 0, r);
	vb_unlock(&p->audio_cs);
	return ok;
}

// ce qui est appelé sur le thread du son va au thread du son du lecteur, tout
// le reste a son thread principal
static int	call(Inst *p, Req *r, int force_main)
{
	if (p->dead)
		return 0;
	if (!force_main && vb_self() == p->process_tid)
		return call_audio(p, r);
	return call_main(p, r);
}

// ---- plugin -> logiciel

static void	serve_master(Inst *p, VbFrame *f, int on_server)
{
	int			size, m = master_marshal(f->op, &size);
	// les plugins passent NULL pendant quils se creent
	AEffect		*fx = p->loading ? 0 : &p->fx;
	intptr_t	ret = 0, val = (intptr_t)f->value;
	uint32_t	in_len = f->len;
	sync_info(p);
	f->len = 0;
	switch (m)
	{
		case M_NONE:
			ret = p->master(fx, f->op, f->index, val, 0, f->opt);
			break;
		case M_STR_IN:
			if (in_len)
				f->data[in_len - 1] = 0;
			ret = p->master(
				fx, f->op, f->index, val, in_len ? f->data : 0, f->opt);
			break;
		case M_STR_OUT:
		{
			char	buf[VB_STR_MAX];
			memset(buf, 0, sizeof buf);
			ret = p->master(fx, f->op, f->index, val, buf, f->opt);
			buf[VB_STR_MAX - 1] = 0;
			f->len = (uint32_t)strlen(buf) + 1;
			memcpy(f->data, buf, f->len);
			break;
		}
		case M_SPECIAL:
			switch (f->op)
			{
				case audioMasterGetTime:
				{
					VstTimeInfo	*t = (VstTimeInfo *)p->master(
						fx, f->op, f->index, val, 0, f->opt);
					if (t)
					{
						memcpy(f->data, t, sizeof *t);
						f->len = sizeof *t;
						ret = 1;
					}
					break;
				}
				case audioMasterGetDirectory:
				{
					const char	*s = (const char *)p->master(
						fx, f->op, f->index, val, 0, f->opt);
					if (s)
					{
						size_t	n = strnlen(s, VB_STR_MAX - 1);
						memcpy(f->data, s, n);
						f->data[n] = 0;
						f->len = (uint32_t)n + 1;
						ret = 1;
					}
					break;
				}
				case audioMasterProcessEvents:
				{	// le MIDI envoyé par le plugin
					uint32_t	n = 0;
					if (in_len >= 4)
						memcpy(&n, f->data, 4);
					if (n > VB_MAXEVENTS_TO_HOST ||
						4 + (size_t)n * sizeof(VbEvent) > in_len)
						break;
					const VbEvent		*e = (const VbEvent *)(f->data + 4);
					const uint8_t		*sx = f->data + 4 + n * sizeof(VbEvent);
					size_t				sx_len = in_len - 4 - n * sizeof(VbEvent);
					VstEvents			*list = (VstEvents *)calloc(
						1, sizeof(VstEvents) + n * sizeof(VstEvent *));
					VstMidiEvent		*me = (VstMidiEvent *)calloc(
						n ? n : 1, sizeof *me);
					VstMidiSysexEvent	*se = (VstMidiSysexEvent *)calloc(
						n ? n : 1, sizeof *se);
					if (list && me && se)
					{
						int	cnt = 0;
						for (uint32_t i = 0; i < n; i++)
						{
							if (e[i].type == kVstSysExType)
							{
								if ((uint64_t)e[i].sysex_off + e[i].sysex_len >
									sx_len)
									continue;
								se[i].type = kVstSysExType;
								se[i].byteSize = sizeof se[i];
								se[i].deltaFrames = e[i].delta;
								se[i].flags = e[i].flags;
								se[i].dumpBytes = (int32_t)e[i].sysex_len;
								se[i].sysexDump = (char *)sx + e[i].sysex_off;
								list->events[cnt++] = (VstEvent *)&se[i];
							}
							else
							{
								me[i].type = kVstMidiType;
								me[i].byteSize = sizeof me[i];
								me[i].deltaFrames = e[i].delta;
								me[i].flags = e[i].flags;
								me[i].noteLength = e[i].note_length;
								me[i].noteOffset = e[i].note_offset;
								memcpy(me[i].midiData, e[i].midi, 4);
								me[i].detune = e[i].detune;
								me[i].noteOffVelocity = (char)e[i].off_velocity;
								list->events[cnt++] = (VstEvent *)&me[i];
							}
						}
						list->numEvents = cnt;
						ret = p->master(fx, f->op, f->index, val, list, f->opt);
					}
					free(list);
					free(me);
					free(se);
					break;
				}
				// le lecteur envoie que ceux avec ptr = NULL
				case audioMasterVendorSpecific:
					ret = p->master(fx, f->op, f->index, val, 0, f->opt);
					break;
				case audioMasterSizeWindow:
					ret = size_window(p, fx, f, on_server);
					break;
			}
			break;
		default:
			break;	// M_REFUSE (le lecteur les envoie pas)
	}
	f->ret = ret;
}

// repond aux appels commencés par le lecteur sur le canal main (linterface, les
// timers ...) et a ceux des autres threads du plugin (thread aux)
static void	serve_loop(Inst *p, VbChan *ch, int in, int reply, int on_server)
{
	while (chan_wait(p, in, 0) && !p->stopping)
	{
		vb_barrier();
		if (ch->msg != VB_MSG_REQ || ch->depth < 1)
			continue;
		if (on_server)
			p->main_tid = vb_self();
		serve_master(p, &ch->f[ch->depth - 1], on_server);
		if (on_server)
			p->main_tid = 0;
		vb_barrier();
		ch->msg = VB_MSG_REPLY;
		sig_send(p, reply);
	}
}

// ---- demarrer / arreter

static int	start(Inst *p, const StartPaths *paths)
{
	if (!plat_start(p, paths))
		return 0;
	if (!p->sh->ok)
	{
		snprintf(p->error, sizeof p->error, "%s",
			p->sh->error[0] ? p->sh->error : "the plugin could not be loaded");
		return 0;
	}
	return 1;
}

// ---- logiciel -> plugin

static void	queue_events(Inst *p, const VstEvents *evs)
{
	vb_lock(&p->ev_cs);
	for (int i = 0; i < evs->numEvents; i++)
	{
		const VstEvent	*e = evs->events[i];
		if (!e || p->n_ev >= VB_MAXEVENTS_TO_PLUGIN)
			continue;
		VbEvent	*q = &p->ev[p->n_ev];
		memset(q, 0, sizeof *q);
		q->type = e->type;
		q->delta = e->deltaFrames < 0 ? 0 : e->deltaFrames;
		q->flags = e->flags;
		if (e->type == kVstMidiType)
		{
			const VstMidiEvent	*m = (const VstMidiEvent *)e;
			memcpy(q->midi, m->midiData, 4);
			q->note_length = m->noteLength;
			q->note_offset = m->noteOffset;
			q->detune = m->detune;
			q->off_velocity = (uint8_t)m->noteOffVelocity;
		}
		else if (e->type == kVstSysExType)
		{
			const VstMidiSysexEvent	*s = (const VstMidiSysexEvent *)e;
			uint32_t				n = s->dumpBytes > 0 ? (uint32_t)s->dumpBytes : 0;
			if (!s->sysexDump || !n || p->sysex_n + n > VB_SYSEX_MAX)
				continue;
			q->sysex_off = p->sysex_n;
			q->sysex_len = n;
			memcpy(p->sysex + p->sysex_n, s->sysexDump, n);
			p->sysex_n += n;
		}
		else
			continue;	// les autres types devenements on les passe pas
		p->n_ev++;
	}
	vb_unlock(&p->ev_cs);
}

static void	process(Inst *p, void **in, void **out, int32_t frames, int mode)
{
	size_t		es = mode == VB_P_DOUBLE ? sizeof(double) : sizeof(float);
	int			nin = p->fx.numInputs < VB_MAXCH ? p->fx.numInputs : VB_MAXCH;
	int			nout = p->fx.numOutputs < VB_MAXCH ? p->fx.numOutputs : VB_MAXCH;
	uint32_t	total = frames > 0 ? (uint32_t)frames : 0, pos = 0, ei = 0;
	vb_lock(&p->audio_cs);
	vb_lock(&p->ev_cs);
	p->process_tid = vb_self();
	VbAudio	*a = &p->sh->au;
	while (pos < total)
	{
		uint32_t	n = total - pos > VB_MAXFRAMES ? VB_MAXFRAMES : total - pos;
		int			ok = !p->dead;
		if (ok)
		{
			a->nin = nin;
			a->nout = nout;
			a->n_events = 0;
			a->sysex_bytes = 0;
			for (int c = 0; c < nin; c++)
			{
				if (in && in[c])
					memcpy(a->in[c], (char *)in[c] + pos * es, n * es);
				else
					memset(a->in[c], 0, n * es);
			}
			while (ei < p->n_ev)
			{	// les evenements qui tombent dans ce bout
				const VbEvent	*e = &p->ev[ei];
				if (pos + n < total && (uint32_t)e->delta >= pos + n)
					break;
				VbEvent	*d = &a->events[a->n_events++];
				*d = *e;
				d->delta = (uint32_t)e->delta > pos ? e->delta - (int32_t)pos
													: 0;
				if ((uint32_t)d->delta >= n)
					d->delta = (int32_t)n - 1;
				if (e->type == kVstSysExType)
				{
					d->sysex_off = a->sysex_bytes;
					memcpy(a->sysex + a->sysex_bytes, p->sysex + e->sysex_off,
						e->sysex_len);
					a->sysex_bytes += e->sysex_len;
				}
				ei++;
			}
			Req	r;
			memset(&r, 0, sizeof r);
			r.kind = VB_K_PROCESS;
			r.op = mode;
			r.value = n;
#ifdef __APPLE__
			// notre CLAP donne une seule fois le temps par bloc. on lenvoie
			// avec le son, ca evite un aller retour
			if (p->master)
			{
				const VstTimeInfo	*ti = (const VstTimeInfo *)p->master(
					&p->fx, audioMasterGetTime, 0, 0, NULL, 0);
				if (ti)
				{
					r.in = ti;
					r.in_len = sizeof *ti;
				}
			}
#endif
			ok = call_audio(p, &r);
		}
		for (int c = 0; c < p->fx.numOutputs; c++)
		{
			if (!out || !out[c])
				continue;
			char	*o = (char *)out[c] + pos * es;
			if (!ok || c >= nout)
			{
				if (mode != VB_P_ACCUMULATE)
					memset(o, 0, n * es);
			}
			else if (mode == VB_P_ACCUMULATE)
			{
				float		*of = (float *)o;
				const float	*s = (const float *)a->out[c];
				for (uint32_t i = 0; i < n; i++)
					of[i] += s[i];
			}
			else
				memcpy(o, a->out[c], n * es);
		}
		pos += n;
	}
	p->n_ev = 0;
	p->sysex_n = 0;
	vb_unlock(&p->ev_cs);
	vb_unlock(&p->audio_cs);
}

static void VSTCALL	vst_process(AEffect *fx, float **in, float **out, int32_t n)
{
	process((Inst *)fx, (void **)in, (void **)out, n, VB_P_ACCUMULATE);
}

static void VSTCALL	vst_process_replacing(
	AEffect *fx, float **in, float **out, int32_t n)
{
	process((Inst *)fx, (void **)in, (void **)out, n, VB_P_REPLACING);
}

static void VSTCALL	vst_process_double(
	AEffect *fx, double **in, double **out, int32_t n)
{
	process((Inst *)fx, (void **)in, (void **)out, n, VB_P_DOUBLE);
}

static void VSTCALL	vst_set_parameter(AEffect *fx, int32_t i, float v)
{
	Req	r;
	memset(&r, 0, sizeof r);
	r.kind = VB_K_SETPARAM;
	r.index = i;
	r.opt = v;
	call((Inst *)fx, &r, 0);
}

static float VSTCALL	vst_get_parameter(AEffect *fx, int32_t i)
{
	Req	r;
	memset(&r, 0, sizeof r);
	r.kind = VB_K_GETPARAM;
	r.index = i;
	return call((Inst *)fx, &r, 0) ? r.ret_opt : 0.0f;
}

static void	inst_free(Inst *p)
{
	vb_mutex_free(&p->audio_cs);
	vb_mutex_free(&p->ev_cs);
	free(p->chunk);
	free(p->spk[0]);
	free(p->spk[1]);
	free(p);
}

static intptr_t	special(Inst *p, Req *r, void *ptr, intptr_t value)
{
	switch (r->op)
	{
		case effClose:
			plat_stop(p);
			inst_free(p);
			return 1;
		case effProcessEvents:
			if (ptr)
				queue_events(p, (const VstEvents *)ptr);
			return 1;
		case effEditGetRect:
		{
			ERect	rc;
			r->out = &rc;
			r->out_cap = sizeof rc;
			if (!call(p, r, 1))
				return 0;
			if (r->out_len == sizeof rc)
			{
				p->rect = rc;
				if (ptr)
					*(ERect **)ptr = &p->rect;
			}
			return (intptr_t)r->ret;
		}
		case effEditOpen:
#ifdef _WIN32
			if (!ptr)
				return 0;
			make_msgwnd(p);
			// un numero de fenetre tient sur 32 bits, en 32 comme en 64 bits
			r->value = (int64_t)(uint32_t)(uintptr_t)ptr;
			return call(p, r, 1) ? (intptr_t)r->ret : 0;
#else
			// linux / mac : vb_stub_edit_open (la fenetre est au lecteur)
			return 0;
#endif
		case effGetChunk:
		{
			if (!ptr)
				return 0;
			size_t	need = VB_FRAME_DATA;
			if (need > p->chunk_cap)
			{
				free(p->chunk);
				p->chunk = (uint8_t *)malloc(need);
				p->chunk_cap = p->chunk ? need : 0;
			}
			if (!p->chunk)
				return 0;
			r->out = p->chunk;
			r->out_cap = (uint32_t)p->chunk_cap;
			if (!call(p, r, 0) || r->ret <= 0)
				return 0;
			size_t	n = (size_t)r->ret;
			// trop gros pour un appel, ca passe par un fichier a part
			if (r->out_len != n)
			{
				Chunk	c;
				if (!chunk_map(p, n, &c))
					return 0;
				Req	q;
				memset(&q, 0, sizeof q);
				q.kind = VB_K_READ_CHUNK;
				q.value = (int64_t)n;
				q.in = c.name;
				q.in_len = (uint32_t)strlen(c.name) + 1;
				int	ok = call(p, &q, 0) && q.ret;
				if (ok && n > p->chunk_cap)
				{
					free(p->chunk);
					p->chunk = (uint8_t *)malloc(n);
					p->chunk_cap = p->chunk ? n : 0;
				}
				if (ok && p->chunk)
					memcpy(p->chunk, c.view, n);
				else
					n = 0;
				chunk_unmap(&c);
				if (!n)
					return 0;
			}
			*(void **)ptr = p->chunk;
			return (intptr_t)n;
		}
		case effSetChunk:
		{
			if (!ptr || value <= 0)
				return 0;
			size_t	n = (size_t)value;
			if (n <= VB_FRAME_DATA)
			{
				r->in = ptr;
				r->in_len = (uint32_t)n;
				return call(p, r, 0) ? (intptr_t)r->ret : 0;
			}
			Chunk	c;
			if (!chunk_map(p, n, &c))
				return 0;
			memcpy(c.view, ptr, n);
			r->flags = VB_F_MAPPED;
			r->in = c.name;
			r->in_len = (uint32_t)strlen(c.name) + 1;
			intptr_t	ret = call(p, r, 0) ? (intptr_t)r->ret : 0;
			chunk_unmap(&c);
			return ret;
		}
		// value = les entrées, ptr = les sorties
		case effSetSpeakerArrangement:
		{
			if (!value || !ptr)
				return 0;
			int32_t	si = speaker_arr_size((void *)value),
					so = speaker_arr_size(ptr);
			uint8_t	*buf = (uint8_t *)malloc(4 + si + so);
			if (!buf)
				return 0;
			memcpy(buf, &si, 4);
			memcpy(buf + 4, (void *)value, si);
			memcpy(buf + 4 + si, ptr, so);
			r->in = buf;
			r->in_len = 4 + si + so;
			r->value = 0;
			intptr_t	ret = call(p, r, 0) ? (intptr_t)r->ret : 0;
			free(buf);
			return ret;
		}
		// value / ptr = la ou le plugin met ses pointeurs
		case effGetSpeakerArrangement:
		{
			uint8_t	*buf = (uint8_t *)malloc(VB_FRAME_DATA);
			if (!buf)
				return 0;
			r->out = buf;
			r->out_cap = VB_FRAME_DATA;
			r->value = 0;
			intptr_t	ret = call(p, r, 0) ? (intptr_t)r->ret : 0;
			uint32_t	off = 0;
			for (int k = 0; k < 2; k++)
			{	// [taille][arrangement] pour lentrée puis la sortie, taille 0 = NULL
				int32_t	n = 0;
				if (off + 4 <= r->out_len)
					memcpy(&n, buf + off, 4);
				off += 4;
				void	*res = 0;
				if (n > 0 && off + (uint32_t)n <= r->out_len)
				{
					if ((size_t)n > p->spk_cap[k])
					{
						free(p->spk[k]);
						p->spk[k] = (uint8_t *)malloc(n);
						p->spk_cap[k] = p->spk[k] ? (size_t)n : 0;
					}
					if (p->spk[k])
					{
						memcpy(p->spk[k], buf + off, n);
						res = p->spk[k];
					}
					off += (uint32_t)n;
				}
				void	**dst = k == 0 ? (void **)value : (void **)ptr;
				if (dst)
					*dst = res;
			}
			free(buf);
			return ret;
		}
		// que sans donnees (genre la molette 'stCA' / 'Whee')
		case effVendorSpecific:
			if (ptr)
				return 0;
			return call(p, r, 0) ? (intptr_t)r->ret : 0;
	}
	return 0;
}

static intptr_t VSTCALL	vst_dispatch(AEffect *fx, int32_t op, int32_t index,
	intptr_t value, void *ptr, float opt)
{
	Inst	*p = (Inst *)fx;
	int		size, m = disp_marshal(op, &size);
	Req		r;
	memset(&r, 0, sizeof r);
	r.kind = VB_K_DISPATCH;
	r.op = op;
	r.index = index;
	r.value = (int64_t)value;
	r.opt = opt;
	if (op != effClose && p->dead)
		return 0;
	int	editor = op == effEditClose || op == effEditKeyDown ||
		op == effEditKeyUp || op == effSetEditKnobMode;
	switch (m)
	{
		case M_NONE:
			// une commande quon connait pas avec des donnees, on peut pas la
			// passer
			if (ptr && op > effGetNumMidiOutputChannels)
				return 0;
			break;
		case M_STR_IN:
			if (ptr)
			{
				r.in = ptr;
				r.in_len = (uint32_t)strnlen(
					(const char *)ptr, VB_STR_MAX - 1) +
					1;
			}
			break;
		case M_STR_OUT:
			if (ptr)
			{
				r.out = ptr;
				r.out_cap = VB_STR_MAX;
			}
			break;
		case M_IN:
			if (ptr)
			{
				r.in = ptr;
				r.in_len = (uint32_t)size;
			}
			break;
		case M_INOUT:
			if (!ptr)
				return 0;
			r.in = ptr;
			r.in_len = (uint32_t)size;
			r.out = ptr;
			r.out_cap = (uint32_t)size;
			break;
		case M_SPECIAL:
			return special(p, &r, ptr, value);
		default:	// M_LOCAL, M_REFUSE
			return 0;
	}
	return call(p, &r, editor) ? (intptr_t)r.ret : 0;
}

// ---- lentrée

static AEffect	*create(AudioMasterCallback master, const StartPaths *paths)
{
	if (!master)
		return 0;
	Inst	*p = (Inst *)calloc(1, sizeof *p);
	if (!p)
		return 0;
	vb_mutex_init(&p->audio_cs);
	vb_mutex_init(&p->ev_cs);
	p->master = master;
	p->loading = 1;
	AEffect	*fx = &p->fx;
	fx->magic = kEffectMagic;
	fx->dispatcher = vst_dispatch;
	fx->process = vst_process;
	fx->setParameter = vst_set_parameter;
	fx->getParameter = vst_get_parameter;
	fx->processReplacing = vst_process_replacing;
	fx->processDoubleReplacing = vst_process_double;
	fx->object = p;
	if (!start(p, paths))
	{
		log_error(paths, p->error);
		plat_stop(p);
		inst_free(p);
		return 0;
	}
	sync_info(p);
	p->loading = 0;
	return fx;
}

#ifdef _WIN32
static AEffect	*create_windows(AudioMasterCallback master,
	const wchar_t *plugin_path, const wchar_t *helper_dir)
{
	StartPaths	paths;
	wchar_t		*leaf = 0;
	DWORD		n = GetFullPathNameW(plugin_path, MAX_PATH, paths.plugin, &leaf);
	if (!n || n >= MAX_PATH || !leaf || !*leaf)
		return 0;
	size_t	dir_len = (size_t)(leaf - paths.plugin);
	wmemcpy(paths.working_dir, paths.plugin, dir_len);
	paths.working_dir[dir_len] = 0;

	int	len = _snwprintf(
		paths.helper, MAX_PATH, L"%ls\\%ls", helper_dir, VB_HELPER);
	if (len < 0 || len >= MAX_PATH)
		return 0;
	return create(master, &paths);
}

static AEffect	*create_from_module(
	AudioMasterCallback master, const wchar_t *plugin_path)
{
	wchar_t	module[MAX_PATH], sibling[MAX_PATH];
	DWORD	n = GetModuleFileNameW(g_self, module, MAX_PATH);
	if (!n || n >= MAX_PATH)
		return 0;
	for (wchar_t *q = module; *q; q++)
		if (*q == L'/')
			*q = L'\\';
	wchar_t	*slash = wcsrchr(module, L'\\');
	if (!slash)
		return 0;

	if (!plugin_path)
	{
		wcscpy(sibling, module);
		wchar_t	*base = sibling + (slash - module) + 1;
		wchar_t	*dot = wcsrchr(base, L'.');
		if (dot)
			*dot = 0;
		size_t	len = wcslen(base);
		if (len > 4 && !_wcsicmp(base + len - 4, VB_SUFFIX))
			len -= 4;
		wchar_t	*ext = base + len;
		if ((size_t)(ext - sibling) + sizeof L".dll" / sizeof(wchar_t) >
			MAX_PATH)
			return 0;
		wcscpy(ext, L".dll");
		plugin_path = sibling;
	}
	*slash = 0;
	return create_windows(master, plugin_path, module);
}

BOOL WINAPI	DllMain(HINSTANCE h, DWORD reason, LPVOID r)
{
	(void)r;
	if (reason == DLL_PROCESS_ATTACH)
		g_self = (HMODULE)h;
	return TRUE;
}

AEffect	*VSTPluginMain(AudioMasterCallback master)
{
	return create_from_module(master, 0);
}

AEffect	*vb_main(AudioMasterCallback master)
{
	return VSTPluginMain(master);
}	// sappelle "main" dehors (pour les vieux logiciels)

AEffect	*VSTCALL VST2BridgeCreateW(
	AudioMasterCallback master, const wchar_t *plugin_path)
{
	return plugin_path && *plugin_path ? create_from_module(master, plugin_path)
		: 0;
}

AEffect	*VSTCALL VST2BridgeCreateA(
	AudioMasterCallback master, const char *plugin_path)
{
	wchar_t	wide[MAX_PATH];
	if (!plugin_path ||
		!MultiByteToWideChar(CP_ACP, 0, plugin_path, -1, wide, MAX_PATH))
		return 0;
	return VST2BridgeCreateW(master, wide);
}

// le CLAP (clap.c) a ce fichier dedans et cree le plugin avec ca. dir = le
// dossier du CLAP, stem = <plugin> de <plugin>.dll (<plugin>_x64.clap ->
// <plugin>.dll). pas besoin du DLL du pont a coté
AEffect	*vb_stub_main(AudioMasterCallback master, const wchar_t *dir,
	const wchar_t *stem, const wchar_t *self_name)
{
	(void)self_name;
	wchar_t	plugin[MAX_PATH];
	int		len = _snwprintf(plugin, MAX_PATH, L"%ls\\%ls.dll", dir, stem);
	if (len < 0 || len >= MAX_PATH)
		return 0;
	return create_windows(master, plugin, dir);
}

int	VST2BridgeStub(void)
{
	return VB_VERSION;
}	// une marque pour le patcher
#else
// le CLAP (clap.c) cree le plugin avec ca. dir = le dossier du CLAP, stem =
// <plugin> de <plugin>.dll
AEffect	*vb_stub_main(
	AudioMasterCallback master, const char *dir, const char *stem)
{
	const StartPaths	paths = {dir, stem};
	return create(master, &paths);
}

// linterface c une fenetre du lecteur : VB_F_TOPLEVEL (linux : le CLAP la met
// dans celle du logiciel, titre "VST2Bridge <token>") ou VB_F_FLOATING (mac :
// fenetre a part)
intptr_t	vb_stub_edit_open(AEffect *fx, int mode)
{
	Inst	*p = (Inst *)fx;
	Req		r;
	memset(&r, 0, sizeof r);
	r.kind = VB_K_DISPATCH;
	r.op = effEditOpen;
	r.flags = mode;
	return call(p, &r, 1) ? (intptr_t)r.ret : 0;
}

int	vb_stub_edit_show(AEffect *fx, int show)
{
	Req	r;
	memset(&r, 0, sizeof r);
	r.kind = VB_K_EDITOR_SHOW;
	r.index = show;
	return call((Inst *)fx, &r, 1) && r.ret;
}

VbView	*vb_stub_view(AEffect *fx)
{
	Inst	*p = (Inst *)fx;
	return p->sh ? &p->sh->view : 0;
}

int	vb_stub_edit_closed(AEffect *fx)
{
	Inst	*p = (Inst *)fx;
	return p->sh && vb_xchg(&p->sh->editor_closed, 0);
}

const char	*vb_stub_token(AEffect *fx)
{
	return ((Inst *)fx)->token;
}
#endif
