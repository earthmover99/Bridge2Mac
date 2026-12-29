// marshal.h : comment les donnees de chaque commande VST2 (ptr, et value pour
// deux dentre elles) passent dun processus a lautre. sert des deux cotés :
// stub.c et host.c
#ifndef VB_MARSHAL_H
#define VB_MARSHAL_H
#include "vst2.h"

enum
{
	// pas de donnees, ptr passe en NULL (si FL donne un ptr sur une commande
	// quon connait pas on refuse)
	M_NONE,
	M_STR_IN,	// ptr = du texte que lautre lit (peut etre NULL)
	M_STR_OUT,	// ptr = la ou lautre ecrit du texte
	M_IN,		// ptr = une structure que lautre lit
	M_INOUT,	// ptr = une structure que lautre lit et modifie
	M_SPECIAL,	// géré a part dans stub.c / host.c
	M_LOCAL,	// le pont repond tout seul
	M_REFUSE	// ca passe pas entre deux processus, on renvoie 0
};

// le plus long texte quon recopie (VST dit entre 8 et 256)
#define VB_STR_MAX 1024

static int	disp_marshal(int op, int *size)
{
	*size = 0;
	switch (op)
	{
		case effSetProgramName:
		case effString2Parameter:
		case effCanDo:
			return M_STR_IN;
		case effGetProgramName:
		case effGetParamLabel:
		case effGetParamDisplay:
		case effGetParamName:
		case effGetProgramNameIndexed:
		case effGetEffectName:
		case effGetErrorText:
		case effGetVendorString:
		case effGetProductString:
		case effShellGetNextPlugin:
			return M_STR_OUT;
		case effGetInputProperties:
		case effGetOutputProperties:
			*size = VST_PIN_PROPERTIES_SIZE;
			return M_INOUT;
		case effGetParameterProperties:
			*size = VST_PARAM_PROPERTIES_SIZE;
			return M_INOUT;
		case effGetMidiProgramName:
		case effGetCurrentMidiProgram:
			*size = VST_MIDI_PROGRAM_NAME_SIZE;
			return M_INOUT;
		case effGetMidiProgramCategory:
			*size = VST_MIDI_PROGRAM_CAT_SIZE;
			return M_INOUT;
		case effGetMidiKeyName:
			*size = VST_MIDI_KEY_NAME_SIZE;
			return M_INOUT;
		case effBeginLoadBank:
		case effBeginLoadProgram:
			*size = VST_PATCH_CHUNK_INFO_SIZE;
			return M_IN;
		case effClose:
		case effEditGetRect:
		case effEditOpen:
		case effGetChunk:
		case effSetChunk:
		case effProcessEvents:
		case effSetSpeakerArrangement:
		case effGetSpeakerArrangement:
		case effVendorSpecific:
			return M_SPECIAL;
		case effEditIdle:	// le lecteur soccupe deja de linterface tout seul
			return M_LOCAL;
		case effEditDraw:
		case effEditMouse:
		case effEditKey:
		case effGetCurrentPosition:
		case effGetDestinationBuffer:
		case effOfflineNotify:
		case effOfflinePrepare:
		case effOfflineRun:
		case effProcessVarIo:
		case effGetIcon:
			return M_REFUSE;
		default:
			return M_NONE;
	}
}

static int	master_marshal(int op, int *size)
{
	*size = 0;
	switch (op)
	{
		case audioMasterCanDo:
			return M_STR_IN;
		case audioMasterGetVendorString:
		case audioMasterGetProductString:
			return M_STR_OUT;
		case audioMasterGetTime:
		case audioMasterProcessEvents:
		case audioMasterGetDirectory:
		case audioMasterVendorSpecific:
		case audioMasterSizeWindow:
			return M_SPECIAL;
		case audioMasterSetTime:
		case audioMasterGetPreviousPlug:
		case audioMasterGetNextPlug:
		case audioMasterOfflineStart:
		case audioMasterOfflineRead:
		case audioMasterOfflineWrite:
		case audioMasterGetOutputSpeakerArrangement:
		case audioMasterSetIcon:
		case audioMasterOpenWindow:
		case audioMasterCloseWindow:
		case audioMasterOpenFileSelector:
		case audioMasterCloseFileSelector:
		case audioMasterEditFile:
		case audioMasterGetChunkFile:
		case audioMasterGetInputSpeakerArrangement:
			return M_REFUSE;
		default:
			return M_NONE;
	}
}

// la taille dun VstSpeakerArrangement (speakers[] a au moins 8 cases)
static int	speaker_arr_size(const void *a)
{
	int32_t	n = ((const int32_t *)a)[1];
	if (n < 8)
		n = 8;
	if (n > 64)
		n = 64;
	return VST_SPEAKER_ARR_HEADER + n * VST_SPEAKER_PROPS_SIZE;
}
#endif
