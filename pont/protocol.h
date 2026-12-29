// protocol.h : comment le pont (stub.c, chargé par le logiciel) parle au
// lecteur (host.c, qui charge le vrai plugin). un bloc de memoire partagée par
// plugin, sans pointeurs dedans, pareil en 32 et en 64 bits.
//
// 3 canaux, chacun une pile dappels (ca peut simbriquer : le logiciel appelle
// le plugin, qui rappelle le logiciel, qui rappelle le plugin ...) :
//   main   linterface du logiciel <-> le thread principal du lecteur. les deux
//   peuvent commencer, un mutex nommé (linux / mac : le mot VbChan.lock) decide
//   qui passe en premier
//   audio  le thread du son du logiciel <-> celui du lecteur. ya que le pont
//   qui commence (process, et tout ce qui est appelé sur ce thread), les
//   retours du plugin simbriquent dedans
//   aux    les autres threads du plugin -> le pont (un a la fois)
// linux / mac (le CLAP lance le lecteur avec wine) : le bloc est un fichier
// ouvert des deux cotés, et chaque signal est un octet sur une des 4 connexions
// locales au lieu dun event :
//   M  pont -> lecteur : main_h        lecteur -> pont : main_s, ready
//   V                                  lecteur -> pont : main_v
//   A  pont -> lecteur : audio_h       lecteur -> pont : audio_s
//   X  pont -> lecteur : aux_h         lecteur -> pont : aux_s
// sur mac le son passe meme pas par sa connexion qd les deux cotés peuvent
// attendre direct sur la memoire partagée (VbInfo.direct) : un signal c +1 sur
// audio.lock (vers le lecteur) ou audio.owner (vers le pont) et un reveil.
// sinon avec wine tout passe par wineserver, un seul processus pour tous les
// plugins, et ca rame.
// les gros paquets passent par des fichiers a part (leur nom est dans lappel)
#ifndef VB_PROTOCOL_H
#define VB_PROTOCOL_H
#include <stdint.h>
#include "vst2.h"

#define VB_MAGIC 0x56324252u // 'V2BR'
#define VB_VERSION 2
#define VB_MAXDEPTH 8 // combien dappels imbriqués par canal
// octets quon passe par appel (les plus gros ont leur propre fichier)
#define VB_FRAME_DATA 65536
#define VB_MAXCH 32 // canaux audio dans chaque sens
// le plus long bout de son dun coup (si c plus long on coupe)
#define VB_MAXFRAMES 4096
// evenements gardés pour le prochain bloc et envoyés dans VbAudio
#define VB_MAXEVENTS_TO_PLUGIN 1024
// evenements renvoyés par audioMasterProcessEvents dans VbFrame.data
#define VB_MAXEVENTS_TO_HOST 1024
#define VB_SYSEX_MAX 65536 // octets SysEx par bout

enum
{
	VB_MSG_NONE = 0,
	VB_MSG_REQ,
	VB_MSG_REPLY
};

enum
{
	VB_OWNER_NONE = 0,
	VB_OWNER_STUB,
	VB_OWNER_HELPER
};

enum
{	// VbFrame.kind
	// pont -> lecteur : dispatcher(op, index, value, data, opt)
	VB_K_DISPATCH = 1,
	VB_K_SETPARAM,	// index, opt
	VB_K_GETPARAM,	// index -> opt
	// canal audio : op = VB_P_*, value = nombre dechantillons (le son est dans
	// VbAudio)
	VB_K_PROCESS,
	// data = le nom du fichier, le lecteur met dedans le resultat du dernier
	// effGetChunk
	VB_K_READ_CHUNK,
	VB_K_QUIT,
	// lecteur -> pont : audioMaster(op, index, value, data, opt)
	VB_K_MASTER,
	// index 1 = montre la fenetre, 0 = la cache (CLAP linux / mac)
	VB_K_EDITOR_SHOW
};

enum
{
	VB_P_REPLACING = 0,
	VB_P_ACCUMULATE,
	VB_P_DOUBLE
};

enum
{	// VbFrame.flags
	// effSetChunk : data c le nom dun mapping (net: un fichier) avec les
	// donnees dedans
	VB_F_MAPPED = 1,
	// effEditOpen (linux) : fenetre nue qui sappelle "VST2Bridge <token>", le
	// CLAP la met dans celle du logiciel
	VB_F_TOPLEVEL = 2,
	// effEditOpen (mac) : fenetre invisible sous la vue du logiciel, qui montre
	// son image (VbView)
	VB_F_EMBED = 8,
	// effEditOpen (mac) : fenetre a part avec sa barre
	VB_F_FLOATING = 4
};

typedef struct
{
	int32_t		kind, op, index, flags;
	int64_t		value;
	float		opt;
	int32_t		pad0;
	int64_t		ret;
	// octets utilisés dans data (demande a laller, reponse au retour)
	uint32_t	len, pad1;
	uint8_t		data[VB_FRAME_DATA];
} VbFrame;

typedef struct
{
	volatile int32_t	depth;	// combien dappels en cours
	// le dernier message : VB_MSG_REQ (lappel depth-1 attend) ou VB_MSG_REPLY
	volatile int32_t	msg;
	// canal main : qui a commencé le premier appel
	volatile int32_t	owner;
	// canal main, linux / mac : 0 ou celui qui a le verrou (remplace le mutex)
	volatile int32_t	lock;
	VbFrame				f[VB_MAXDEPTH];
} VbChan;

// un evenement MIDI ou SysEx (VstMidiEvent / VstMidiSysexEvent sans les
// pointeurs)
typedef struct
{
	int32_t		type;	// kVstMidiType / kVstSysExType
	int32_t		delta, flags, note_length, note_offset;
	uint8_t		midi[4];
	int8_t		detune;
	uint8_t		off_velocity;
	uint8_t		pad[2];
	uint32_t	sysex_off, sysex_len;
} VbEvent;

// les infos AEffect du plugin, le lecteur les met a jour avant chaque message
typedef struct
{
	int32_t				numPrograms, numParams, numInputs, numOutputs, flags, initialDelay,
		uniqueID, version;
	float				ioRatio;
	int32_t				has_replacing, has_double;
	// signaux du son : 1 = le pont peut se passer de la connexion, 2 = le
	// lecteur aussi, donc on sen passe
	volatile int32_t	direct;
} VbInfo;

typedef struct
{
	int32_t		nin, nout;
	uint32_t	n_events, sysex_bytes;
	VbEvent		events[VB_MAXEVENTS_TO_PLUGIN];
	uint8_t		sysex[VB_SYSEX_MAX];
	// qd le son est en float ca prend que la premiere moitié de chaque ligne
	double		in[VB_MAXCH][VB_MAXFRAMES];
	double		out[VB_MAXCH][VB_MAXFRAMES];
} VbAudio;

// linterface dans la fenetre du logiciel (mac). on peut pas mettre la fenetre
// dun autre processus dedans, mais on peut montrer son image : pont-natif.dylib
// la donne (Core Animation) et le CLAP laffiche avec un CALayerHost.
// la vraie fenetre est au meme endroit, invisible, et elle prend la souris que
// qd elle est sur la partie visible : comme ca les clics arrivent au plugin
// normalement. elle devient jamais active, donc le clavier reste au logiciel
typedef struct
{
	char				title[40];	// lecteur : le titre de la fenetre
	// lecteur : le numero de limage, 0 = pas encore
	volatile uint32_t	context;
	volatile int32_t	window;		// lecteur : le numero de la fenetre
	// pont : le coin en haut a gauche de la vue a lecran, y descend depuis le
	// haut de lecran principal
	volatile int32_t	x, y;
	volatile int32_t	mouse;	// pont : 1 = la fenetre prend la souris
} VbView;

typedef struct
{
	uint32_t			magic, version;
	// mis par le lecteur avant "ready" : 1 = plugin chargé
	int32_t				ok;
	// on a fermé la fenetre a part (mac), le CLAP le dit au logiciel
	volatile int32_t	editor_closed;

	union
	{
		char	error[256];
		VbView	view;
	};	// error : jusqua "ready" si ok vaut 0. view : apres

	VbInfo	info;
	VbChan	main, audio, aux;
	VbAudio	au;
} VbShared;

_Static_assert(sizeof(VbFrame) == 48 + VB_FRAME_DATA, "VbFrame layout");
_Static_assert(sizeof(VbEvent) == 36, "VbEvent layout");
_Static_assert(4 + VB_MAXEVENTS_TO_HOST * sizeof(VbEvent) <= VB_FRAME_DATA,
	"MIDI output fits in a frame");
_Static_assert(sizeof(VbInfo) == 48, "VbInfo layout");

// le nom des objets : "Local\V2B<pid du logiciel>_<n>_<suffixe>"
#define VB_OBJ_MAP "m"
#define VB_OBJ_READY "r"   // lecteur -> pont : plugin chargé (ou raté)
#define VB_OBJ_MUTEX "x"   // canal main : qui commence le premier appel
#define VB_OBJ_MAIN_H "mh" // -> thread principal du lecteur
#define VB_OBJ_MAIN_S "ms" // -> pont, appel commencé par le pont
// -> pont, appel commencé par le lecteur (c le thread serveur du pont qui
// repond)
#define VB_OBJ_MAIN_V "mv"
#define VB_OBJ_AUDIO_H "ah"
#define VB_OBJ_AUDIO_S "as"
#define VB_OBJ_AUX_H "xh"
#define VB_OBJ_AUX_S "xs"
#define VB_OBJ_CHUNK "c" // + un numero : la place pour un gros paquet

// la marque du pont : le patcher saute les DLL qui lont (c des ponts, pas des
// plugins)
#define VB_STUB_EXPORT "VST2BridgeStub"
#endif
