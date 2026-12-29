#ifndef VST2BRIDGE_API_H
#define VST2BRIDGE_API_H

#include <stddef.h>
#include "vst2.h"

#ifdef __cplusplus
extern "C"
{
#endif

	/* les fonctions du DLL windows. faut donner le chemin complet du plugin.
	 * A c avec lencodage ANSI de windows, W c en UTF-16. le chemin fait
	 * MAX_PATH max (avec le zero a la fin). le lecteur est a coté de ce DLL.
	 * renvoie NULL si ca rate. on ferme avec effClose, et faut garder le DLL
	 * chargé tant que tout est pas fermé.
	 */
	AEffect *VSTCALL VST2BridgeCreateA(
		AudioMasterCallback master, const char *plugin_path);
	AEffect	*VSTCALL VST2BridgeCreateW(
		AudioMasterCallback master, const wchar_t *plugin_path);

#ifdef __cplusplus
}
#endif
#endif
