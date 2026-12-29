#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#include <dispatch/dispatch.h>
#include "protocol.h"
// linterface du plugin dans FL (VbView dans protocol.h) : montre limage de la
// fenetre, dit au lecteur ou elle est et qd la souris est dessus.
// faut utiliser que des classes du systeme : chaque CLAP charge sa copie de ce
// fichier et deux classes du meme nom ca se marche dessus
@interface CALayerHost : CALayer
@property uint32_t contextId;
@end

static int	mouse_over(NSView *view, VbView *v)
{
	NSWindow	*win = view.window;
	if (!v->context || !win || !win.visible || !NSApp.active ||
		view.hiddenOrHasHiddenAncestor)
		return 0;
	NSPoint	m = NSEvent.mouseLocation, p = [win convertPointFromScreen:m];
	if (!NSPointInRect([view convertPoint:p fromView:nil], view.bounds))
		return 0;
	// ya quoi devant a cet endroit : faut que ce soit notre fenetre, avec juste
	// celle du plugin (invisible) avant
	NSInteger	top = [NSWindow windowNumberAtPoint:m
		belowWindowWithWindowNumber:0];
	if (top == v->window && top)
		top = [NSWindow windowNumberAtPoint:m belowWindowWithWindowNumber:top];
	if (top != win.windowNumber)
		return 0;
	NSView	*content = win.contentView,
		*hit = [content hitTest:content.superview
		? [content.superview convertPoint:p fromView:nil]
		: p];
	return hit && ([hit isDescendantOf:view] || [view isDescendantOf:hit]);
}

static void	fit_host_layers(NSView *view)
{
	static Class	hostClass;
	if (!hostClass)
		hostClass = NSClassFromString(@"CALayerHost");
	if (!hostClass || !view.layer)
		return;
	for (CALayer *l in view.layer.sublayers)
		if ([l isKindOfClass:hostClass])
		{
			l.bounds = view.layer.bounds;
			l.position = CGPointZero;
		}
}

// affiche le plugin dans FL. si ca marche pas au bout de 4 secondes ya un
// bouton pour louvrir a part
void	*pont_panel(void *parent, void *instance, VbView *v, int w, int h,
	void (*openEditor)(void *))
{
	if (!parent || !v || ![NSThread isMainThread])
		return NULL;
	NSView	*host = (NSView *)parent;
	if (![host isKindOfClass:NSView.class])
		return NULL;
	NSView	*view = [[NSView alloc]
		initWithFrame:NSMakeRect(0,
		host.flipped ? 0 : host.bounds.size.height - h, w,
		h)];
	view.autoresizingMask = host.flipped ? NSViewMaxYMargin : NSViewMinYMargin;
	view.wantsLayer = YES;
	view.layer.masksToBounds = YES;
	[host addSubview:view];
	// la cible du bouton. ce timer tourne jamais, ya que le clic qui le lance
	NSTimer	*action = [NSTimer timerWithTimeInterval:3600
		repeats:YES
		block:^(NSTimer *a) {
		(void)a;
		dispatch_async(dispatch_get_main_queue(), ^{ openEditor(instance); });
	}];
	__block	uint32_t shown = 0;
	__block	int ticks = 0, button = 0;
	NSTimer	*t = [NSTimer
		timerWithTimeInterval:1 / 60.0
		repeats:YES
		block:^(NSTimer *timer) {
		uint32_t	c = v->context;
		if (c != shown)
		{
			shown = c;
			view.layer.sublayers = nil;
			Class	k = NSClassFromString(@"CALayerHost");
			if (c && k)
			{
				CALayerHost	*l = [k layer];
				l.contextId = c;
				l.anchorPoint = CGPointZero;
				l.position = CGPointZero;
				l.bounds = view.layer.bounds;
				[view.layer addSublayer:l];
			}
		}
		if (!c && !button && ++ticks > 240)
		{	// 4 s sans image
			button = 1;
			NSButton	*b = [NSButton
				buttonWithTitle:@"Ouvrir l’interface du VST"
				target:action
				action:@selector(fire)];
			b.frame = NSMakeRect(12, 13, 256, 34);
			[view addSubview:b];
			dispatch_async(dispatch_get_main_queue(), ^{ openEditor(instance); });
		}
		fit_host_layers(view);
		if (!view.window)
		{
			v->mouse = 0;
			return;
		}
		NSRect	r = [view.window
			convertRectToScreen:[view convertRect:view.bounds
			toView:nil]];
		v->x = (int32_t)lround(r.origin.x);
		v->y = (int32_t)lround(
			NSMaxY(NSScreen.screens.firstObject.frame) -
			NSMaxY(r));
		// si tes en train de glisser un truc on change rien
		if (!NSEvent.pressedMouseButtons)
			v->mouse = mouse_over(view, v);
		(void)timer;
	}];
	t.tolerance = 0.004;
	[NSRunLoop.mainRunLoop addTimer:t forMode:NSRunLoopCommonModes];
	NSArray	*all = [[NSArray alloc] initWithObjects:view, t, action, nil];
	[view release];
	return all;
}

void	pont_resize_panel(void *handle, int w, int h)
{
	if (!handle)
		return;
	NSView	*view = [(NSArray *)handle objectAtIndex:0];
	NSRect	f = view.frame;
	if (!view.superview.flipped)
		f.origin.y += f.size.height - h;
	f.size = NSMakeSize(w, h);
	view.frame = f;
	fit_host_layers(view);
}

void	pont_remove_panel(void *handle)
{
	if (!handle)
		return;
	NSArray	*all = (NSArray *)handle;
	NSView	*view = [all objectAtIndex:0];
	[[all objectAtIndex:1] invalidate];
	[[all objectAtIndex:2] invalidate];
	for (NSView *b in view.subviews)
		if ([b isKindOfClass:NSButton.class])
		{
			((NSButton *)b).target = nil;
			((NSButton *)b).action = NULL;
		}
	[view removeFromSuperview];
	[all release];
}
