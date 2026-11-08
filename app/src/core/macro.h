/* Macros: small G-code files the operator picks on the Macros page. Nothing is built in -
 * Sea Otter lists whatever .nc files are in the macro folders:
 *
 *   <app folder> macro-*.nc     /ddcsv4/macro-*.nc on the controller: installed and updated
 *                               with the USB package (the package brings a default set)
 *   <programs>/macros  (*.nc)  /local/macros/ = the CNCDISK network share, folder "macros":
 *                               add or edit your own from a PC, no USB stick needed
 *
 * A macro file is plain G-code. Optional header comments at the top:
 *   (name: Park)                shown on the Macros page (default: the file name)
 *   (info: Z up, then XY ...)   one line under the name
 *   (needs: homed)              refused until the machine is homed
 * and {placeholders}, filled in when the macro is armed:
 *   {jog.safe_z}  {macro.park_x}  ...   any setting key (Settings / API names)
 *   {machine.x} {work.z} ...            the position at that moment (x y z a)
 *   {max:A,B}  {min:A,B}                A, B = numbers or any of the names above
 *   {tool} {tool.prev} {tool.dia} {tool.len}   tool-change macros: the tool an M6 asks for,
 *                               the one in now, the new one's size (Tools table)
 * Tool-change macros (Settings > Tool change > Run a macro) are found by name in the same
 * folders: toolchange-T<n>.nc (one per tool) first, else toolchange.nc (all tools).
 * Running one is like running a program: it is armed on the Run page, Start runs it, Pause
 * holds it, Reset stops it - and afterwards the loaded program is back as it was. */
#ifndef MACRO_H
#define MACRO_H
#include "../common.h"

#define MACRO_MAX 40
typedef struct {
	char name[48], info[96], path[256];
	bool needs_homed;
	bool user;                       /* from the network-share folder (vs the package) */
	bool builtin;                    /* built into the app (the directional probes), path "builtin:..." */
} macro_t;

/* Built in (always there): Probe X+ X- Y+ Y- Z-, path "builtin:probe-x+" ... */
const char *macro_builtin_text(const char *path);       /* NULL: not built in */
const char *macro_builtin_probe(int axis, int dir);     /* its path, NULL for Z+ / A */

/* Macros on keys (Run page, jog pane, F5): slots F1 F2 F3 F4 F6, by macro name, kept in
 * <work data>.keys ("F1 Park" per line) */
#define MACRO_KEYS 5
extern char macro_keys[MACRO_KEYS][48];
const char *macro_key_name(int slot);                   /* "F1" ... "F6" */
int macro_key_slot(const char *key);                    /* "F1" -> 0 ... "F6" -> 4, -1 */
int macro_key_of(const char *name);                     /* the slot that macro is on, -1 */
void macro_keys_load(void);
int macro_keys_save(void);

extern char macro_dir_sys[256], macro_dir_user[256];   /* set by main; "" = not used */

int macro_scan(macro_t *list, int max);                 /* sorted by name; returns the count */
int macro_find(const char *name_or_file, macro_t *out); /* 0 found */
/* the file with its {placeholders} filled in; malloc'd text, or NULL with err set */
char *macro_expand_file(const char *path, size_t *len, char *err, size_t errsz);
int macro_expand(const char *src, size_t n, char *out, size_t cap, char *err, size_t errsz);

#endif
