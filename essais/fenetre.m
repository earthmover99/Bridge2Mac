// Ouvre l'interface d'un plugin dans une vue Mac, comme le fait un logiciel de musique, et enregistre ce que l'écran montre.
//   fenetre <plugin.clap> <image.png> [secondes]
// Un carré rouge est posé par-dessus le coin de l'interface : il doit la cacher.
#import <AppKit/AppKit.h>
#include <dlfcn.h>
#include "../pont/clap/clap.h"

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

static void	tourne(double s)
{
	NSDate	*f = [NSDate dateWithTimeIntervalSinceNow:s];
	while (f.timeIntervalSinceNow > 0)
	{
		NSEvent	*e = [NSApp
			nextEventMatchingMask:NSEventMaskAny
			untilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]
			inMode:NSDefaultRunLoopMode
			dequeue:YES];
		if (e)
			[NSApp sendEvent:e];
	}
}

static int	photo(NSWindow *w, const char *nom)
{
	CGImageRef	(*f)(CGRect, uint32_t, uint32_t, uint32_t) = dlsym(
		RTLD_DEFAULT, "CGWindowListCreateImage");
	// cette fenêtre seule
	CGImageRef	i = f ? f(CGRectNull, 1 << 3, (uint32_t)w.windowNumber, 1) : 0;
	if (!i)
		return 0;
	NSBitmapImageRep	*r = [[NSBitmapImageRep alloc] initWithCGImage:i];
	return [[r representationUsingType:NSBitmapImageFileTypePNG
		properties:@{}] writeToFile:@(nom) atomically:YES];
}

int	main(int n, char **a)
{
	if (n < 3)
	{
		puts("fenetre <plugin.clap> <image.png> [secondes]");
		return 2;
	}
	[NSApplication sharedApplication];
	[NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
	[NSApp finishLaunching];
	NSString					*nom = [[@(a[1]) lastPathComponent] stringByDeletingPathExtension];
	void						*m = dlopen([[NSString stringWithFormat:@"%s/Contents/MacOS/%@", a[1],
		nom] UTF8String],
		RTLD_NOW | RTLD_LOCAL);
	const clap_plugin_entry_t	*e = m ? dlsym(m, "clap_entry") : 0;
	if (!e || !e->init(a[1]))
	{
		puts("ECHEC chargement");
		return 1;
	}
	const clap_plugin_factory_t	*f = e->get_factory(CLAP_PLUGIN_FACTORY_ID);
	if (!f->get_plugin_count(f))
	{
		puts("ECHEC : pas de plugin");
		return 1;
	}
	clap_host_t			h = {CLAP_VERSION_INIT, 0, "fenetre", "PontVST", "", "1", h_ext,
			h_rien, h_rien, h_rien};
	const clap_plugin_t	*c = f->create_plugin(
		f, &h, f->get_plugin_descriptor(f, 0)->id);
	if (!c || !c->init(c))
	{
		puts("ECHEC init");
		return 1;
	}
	const clap_plugin_gui_t	*g = c->get_extension(c, CLAP_EXT_GUI);
	uint32_t				l = 0, t = 0;
	if (!g->create(c, "cocoa", false) || !g->get_size(c, &l, &t))
	{
		puts("ECHEC create");
		return 1;
	}
	printf("taille %u x %u\n", l, t);
	NSWindow	*w = [[NSWindow alloc]
		initWithContentRect:NSMakeRect(80, 80, l + 40, t + 40)
		styleMask:NSWindowStyleMaskTitled
		backing:NSBackingStoreBuffered
		defer:NO];
	w.title = @"Essai PontVST";
	NSView	*v = [[NSView alloc] initWithFrame:NSMakeRect(20, 20, l, t)];
	[w.contentView addSubview:v];
	NSBox	*r = [[NSBox alloc] initWithFrame:NSMakeRect(20, t - 60, 80, 80)];
	r.boxType = NSBoxCustom;
	r.fillColor = NSColor.redColor;
	[w.contentView addSubview:r];
	[w orderFront:nil];
	clap_window_t	cw = {.api = "cocoa", .cocoa = v};
	if (!g->set_parent(c, &cw))
	{
		puts("ECHEC set_parent");
		return 1;
	}
	g->show(c);
	tourne(n > 3 ? atof(a[3]) : 3);
	printf("photo %s\n", photo(w, a[2]) ? "ok" : "refusée");
	g->destroy(c);
	tourne(0.3);
	int	reste = (int)v.subviews.count,
		encore = g->create(c, "cocoa", false) && g->set_parent(c, &cw) &&
		g->show(c);
	tourne(1.5);
	char	p2[1024];
	snprintf(p2, sizeof p2, "%s.2.png", a[2]);
	photo(w, p2);
	printf("fermée : %d vue restante ; rouverte : %d\n", reste, encore);
	g->destroy(c);
	c->destroy(c);
	e->deinit();
	return reste || !encore;
}
