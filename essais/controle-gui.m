// Petit hôte CLAP : charge un plugin créé par PontVST, joue une note et mesure le son et le temps de calcul.
//   hote <plugin.clap>        code 0 = chargé et traité sans erreur
#import <AppKit/AppKit.h>
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "../pont/clap/clap.h"

#define BLOC 512

static const void	*h_ext(const clap_host_t *h, const char *id)
{
	(void)h;
	(void)id;
	return 0;
}

static void	h_rien(const clap_host_t *h)
{
	(void)h;
}

static clap_event_note_t	note;
static uint32_t				nb;

static uint32_t	ev_n(const clap_input_events_t *l)
{
	(void)l;
	return nb;
}

static const clap_event_header_t	*ev_get(
	const clap_input_events_t *l, uint32_t i)
{
	(void)l;
	(void)i;
	return &note.header;
}

static bool	ev_push(const clap_output_events_t *l, const clap_event_header_t *e)
{
	(void)l;
	(void)e;
	return true;
}

static double	ms(void)
{
	struct timespec	t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

int	main(int n, char **a)
{
	[NSApplication sharedApplication];
	if (n < 2)
	{
		printf("hote <plugin.clap>\n");
		return 2;
	}
	char	p[2048], nom[512];
	snprintf(p, sizeof p, "%s", a[1]);
	size_t	l = strlen(p);
	while (l > 1 && p[l - 1] == '/')
		p[--l] = 0;
	const char	*b = strrchr(p, '/');
	snprintf(nom, sizeof nom, "%s", b ? b + 1 : p);
	char	*pt = strrchr(nom, '.');
	if (pt)
		*pt = 0;
	char	bin[4096];
	snprintf(bin, sizeof bin, "%s/Contents/MacOS/%s", p, nom);
	void	*m = dlopen(bin, RTLD_NOW | RTLD_LOCAL);
	if (!m)
	{
		printf("ECHEC dlopen : %s\n", dlerror());
		return 1;
	}
	const clap_plugin_entry_t	*e = dlsym(m, "clap_entry");
	if (!e || !e->init(p))
	{
		printf("ECHEC init\n");
		return 1;
	}
	const clap_plugin_factory_t	*f = e->get_factory(CLAP_PLUGIN_FACTORY_ID);
	double						t0 = ms();
	if (!f || f->get_plugin_count(f) < 1)
	{
		printf("ECHEC : plugin non charge (voir $TMPDIR/vst2bridge.log)\n");
		return 1;
	}
	const clap_plugin_descriptor_t	*d = f->get_plugin_descriptor(f, 0);
	if (!d)
	{
		printf("ECHEC descripteur\n");
		return 1;
	}
	printf("%s, de %s, charge en %.0f ms\n", d->name, d->vendor, ms() - t0);
	clap_host_t			h = {CLAP_VERSION_INIT, 0, "hote", "PontVST", "", "1", h_ext,
			h_rien, h_rien, h_rien};
	const clap_plugin_t	*c = f->create_plugin(f, &h, d->id);
	if (!c || !c->init(c) || !c->activate(c, 48000, 1, BLOC) ||
		!c->start_processing(c))
	{
		printf("ECHEC demarrage\n");
		return 1;
	}
	const clap_plugin_gui_t	*gui = c->get_extension(c, CLAP_EXT_GUI);
	NSView					*view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 280, 60)];
	clap_window_t			w = {.api = "cocoa", .cocoa = view};
	uint32_t				width, height;
	if (!gui || !gui->is_api_supported(c, "cocoa", false) ||
		!gui->create(c, "cocoa", false) || !gui->get_size(c, &width, &height) ||
		!width || !height || !gui->set_parent(c, &w) || !gui->show(c) ||
		view.subviews.count != 1)
		return 3;
	if (!gui->hide(c) || !gui->show(c))
		return 4;
	printf("Cocoa %u x %u, actions OK\n", width, height);
	gui->destroy(c);
	if (view.subviews.count || !gui->create(c, "cocoa", true) || !gui->show(c))
		return 5;
	gui->hide(c);
	gui->destroy(c);
	[view release];
	static float		in[16][2][BLOC], out[16][2][BLOC];
	float				*pi[16][2], *po[16][2];
	clap_audio_buffer_t	bi[16], bo[16];
	memset(bi, 0, sizeof bi);
	memset(bo, 0, sizeof bo);
	const clap_plugin_audio_ports_t	*ports = c->get_extension(
		c, CLAP_EXT_AUDIO_PORTS);
	uint32_t						ni = ports ? ports->count(c, true) : 0,
		no = ports ? ports->count(c, false) : 1;
	if (ni > 16)
		ni = 16;
	if (no > 16)
		no = 16;
	for (int i = 0; i < 16; i++)
	{
		for (int k = 0; k < 2; k++)
		{
			pi[i][k] = in[i][k];
			po[i][k] = out[i][k];
		}
		bi[i].data32 = pi[i];
		bi[i].channel_count = 2;
		bo[i].data32 = po[i];
		bo[i].channel_count = 2;
		clap_audio_port_info_t	info;
		if (ports && (uint32_t)i < ni && ports->get(c, i, true, &info))
			bi[i].channel_count = info.channel_count;
		if (ports && (uint32_t)i < no && ports->get(c, i, false, &info))
			bo[i].channel_count = info.channel_count;
	}
	memset(&note, 0, sizeof note);
	note.header.size = sizeof note;
	note.header.type = CLAP_EVENT_NOTE_ON;
	note.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
	note.key = 60;
	note.velocity = 0.8;
	note.note_id = -1;
	clap_input_events_t		ie = {0, ev_n, ev_get};
	clap_output_events_t	oe = {0, ev_push};
	clap_process_t			pr;
	memset(&pr, 0, sizeof pr);
	pr.frames_count = BLOC;
	pr.audio_inputs = bi;
	pr.audio_outputs = bo;
	pr.audio_inputs_count = ni;
	pr.audio_outputs_count = no;
	pr.in_events = &ie;
	pr.out_events = &oe;
	double	max = 0, total = 0;
	float	pic = 0;
	int		faux = 0;
	for (int i = 0; i < 400; i++)
	{
		nb = i == 0;
		pr.steady_time = (int64_t)i * BLOC;
		double	t = ms();
		if (c->process(c, &pr) == CLAP_PROCESS_ERROR)
			faux++;
		t = ms() - t;
		total += t;
		if (i > 5 && t > max)
			max = t;
		for (int k = 0; k < BLOC; k++)
		{
			float	v = fabsf(out[0][0][k]);
			if (v > pic)
				pic = v;
		}
	}
	printf(
		"niveau maximum %.4f, bloc de 512 : %.2f ms en moyenne, %.2f ms au pire (limite 10.7), erreurs %d\n",
		pic, total / 400, max, faux);
	c->stop_processing(c);
	c->deactivate(c);
	c->destroy(c);
	e->deinit();
	return faux ? 1 : 0;
}
