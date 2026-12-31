#include "sideload.h"
#include "dbg.h"
#include "datapath.h"
#include "memory.h"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>

/*
    The table is built once at startup by listing the directory, so a
    lookup during loading costs a walk over a handful of entries and
    never touches the disk. There is no sensible upper bound on what
    someone might drop in, but a development folder holds a few files
    at a time, so the array grows by doubling rather than being
    fixed.
*/

#define SIDE_C_InitialCapacity 16

typedef struct sSideEntry
{
    uint32_t key;
    char     path[MAX_PATH];   /* empty for an interpret.txt entry */
} tSideEntry;

int SIDE_gb_Enabled = 0;
int SIDE_gi_Count = 0;

static char        SIDE_gs_Dir[MAX_PATH];
static tSideEntry* SIDE_gp_Entries = NULL;
static int         SIDE_gi_Capacity = 0;


/* Eight hex digits, optionally 0x-prefixed, and nothing else before
   the extension. Returns FALSE for a name that is not a key. */
static BOOL SIDE_b_KeyFromName(const char* name, uint32_t* keyRet)
{
    uint32_t key = 0;
    int digits = 0;

    if (name[0] == '0' && (name[1] == 'x' || name[1] == 'X'))
        name += 2;

    while (*name && *name != '.')
    {
        char c = *name++;
        int v;

        if (c >= '0' && c <= '9')       v = c - '0';
        else if (c >= 'a' && c <= 'f')  v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')  v = c - 'A' + 10;
        else return FALSE;

        key = (key << 4) | (uint32_t)v;
        if (++digits > 8)
            return FALSE;
    }

    if (digits != 8)
        return FALSE;

    *keyRet = key;
    return TRUE;
}


static tSideEntry* SIDE_p_Find(uint32_t key)
{
    int i;

    for (i = 0; i < SIDE_gi_Count; i++)
    {
        if (SIDE_gp_Entries[i].key == key)
            return &SIDE_gp_Entries[i];
    }
    return NULL;
}


static tSideEntry* SIDE_p_Add(uint32_t key)
{
    tSideEntry* entry = SIDE_p_Find(key);

    if (entry)
        return entry;

    if (SIDE_gi_Count == SIDE_gi_Capacity)
    {
        int wanted = SIDE_gi_Capacity ? SIDE_gi_Capacity * 2
                                      : SIDE_C_InitialCapacity;
        tSideEntry* grown = (tSideEntry*)realloc(SIDE_gp_Entries,
                                                 wanted * sizeof(tSideEntry));
        if (!grown)
            return NULL;

        SIDE_gp_Entries = grown;
        SIDE_gi_Capacity = wanted;
    }

    entry = &SIDE_gp_Entries[SIDE_gi_Count++];
    entry->key = key;
    entry->path[0] = '\0';
    return entry;
}


/* interpret.txt: one key per line, # and // start a comment. */
static void SIDE_ReadInterpretList(void)
{
    char  path[MAX_PATH];
    char  line[256];
    FILE* fh;

    if (snprintf(path, sizeof(path), "%sinterpret.txt", SIDE_gs_Dir)
            >= (int)sizeof(path))
    {
        DBG_OutputDebugString("SIDE: path too long: %sinterpret.txt\n",
                              SIDE_gs_Dir);
        return;
    }
    fh = fopen(path, "r");
    if (!fh)
        return;

    while (fgets(line, sizeof(line), fh))
    {
        char* p = line;
        char* end;
        uint32_t key;

        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '#' || *p == '\0' || *p == '\n' || *p == '\r'
            || (p[0] == '/' && p[1] == '/'))
            continue;

        /* Trim whatever follows the token, so a trailing comment or a
           name written after the key is harmless. */
        end = p;
        while (*end && *end != ' ' && *end != '\t'
               && *end != '\n' && *end != '\r')
            end++;
        *end = '\0';

        if (SIDE_b_KeyFromName(p, &key))
        {
            if (SIDE_p_Add(key))
                DBG_OutputDebugString("SIDE: 0x%08x will be interpreted\n", key);
        }
        else
        {
            DBG_OutputDebugString("SIDE: interpret.txt: not a key: %s\n", p);
        }
    }

    fclose(fh);
}


/* One file for all of them: data/scripts.pak, when it is there, stands
   for the loose files. Opening some two thousand files one at a time is
   slow on a memory card. "SIDP", the number of entries, the entries
   sorted by key, then the contents; made by vita/outils/paquet_scripts.py. */
typedef struct sSidePack { uint32_t key, offset, size; } tSidePack;
static FILE*      SIDE_gp_PackFile;
static tSidePack* SIDE_gp_Pack;
static uint32_t   SIDE_gul_PackCount;

static const tSidePack* SIDE_p_FindPacked(uint32_t key)
{
    uint32_t low = 0, high = SIDE_gul_PackCount;

    while (low < high)
    {
        uint32_t mid = (low + high) / 2;

        if (SIDE_gp_Pack[mid].key < key)
            low = mid + 1;
        else
            high = mid;
    }
    return low < SIDE_gul_PackCount && SIDE_gp_Pack[low].key == key
               ? &SIDE_gp_Pack[low] : NULL;
}

static BOOL SIDE_b_OpenPack(void)
{
    char     path[MAX_PATH];
    uint32_t head[2];

    if (snprintf(path, sizeof(path), "%sscripts.pak", SIDE_gs_Dir)
            >= (int)sizeof(path))
        return FALSE;
    SIDE_gp_PackFile = fopen(path, "rb");
    if (!SIDE_gp_PackFile)
        return FALSE;
    if (fread(head, 4, 2, SIDE_gp_PackFile) == 2
        && memcmp(head, "SIDP", 4) == 0 && head[1] && head[1] < 65536)
    {
        SIDE_gp_Pack = (tSidePack*)malloc(head[1] * sizeof(tSidePack));
        if (SIDE_gp_Pack && fread(SIDE_gp_Pack, sizeof(tSidePack), head[1],
                                  SIDE_gp_PackFile) == head[1])
        {
            SIDE_gul_PackCount = head[1];
            DBG_OutputDebugString("SIDE: %u scripts in %s\n",
                                  (unsigned)head[1], path);
            return TRUE;
        }
        free(SIDE_gp_Pack);
        SIDE_gp_Pack = NULL;
    }
    DBG_OutputDebugString("SIDE: %s cannot be used\n", path);
    fclose(SIDE_gp_PackFile);
    SIDE_gp_PackFile = NULL;
    return FALSE;
}

static char* SIDE_pc_ReadPacked(const tSidePack* entry, int* sizeRet)
{
    char* buffer = (char*)MEM_p_Malloc((size_t)entry->size + 1,
                                       "a sideloaded file");

    if (!buffer)
        return NULL;
    if (fseek(SIDE_gp_PackFile, (long)entry->offset, SEEK_SET) != 0
        || fread(buffer, 1, entry->size, SIDE_gp_PackFile) != entry->size)
    {
        free(buffer);
        DBG_OutputDebugString("SIDE: short read on 0x%08x\n", entry->key);
        return NULL;
    }
    buffer[entry->size] = '\0';
    if (sizeRet)
        *sizeRet = (int)entry->size;
    return buffer;
}


void SIDE_InitModule(void)
{
    SDL_PathInfo info;
    char**       names;
    int          count = 0;
    int          i;

    SIDE_gb_Enabled = 0;
    SIDE_gi_Count = 0;

    /* The folder keeps its separator, so everything below can just
       append. An exe sitting deep enough that the folder name does
       not fit is not a case worth handling beyond declining to
       look. */
    if (!DPT_b_ExePath("data/", SIDE_gs_Dir, sizeof(SIDE_gs_Dir)))
        return;

    if (!SDL_GetPathInfo(SIDE_gs_Dir, &info)
        || info.type != SDL_PATHTYPE_DIRECTORY)
        return;   /* no folder, nothing to do, normal install */

    if (SIDE_b_OpenPack())
    {
        SIDE_ReadInterpretList();
        SIDE_gb_Enabled = 1;
        return;
    }

    /* Everything in the folder, by name and without the folder in
       front of it -- which is what the directory walk this replaced
       answered with as well. No pattern: the names worth having are
       eight hex digits and an extension, which is not a wildcard, and
       SIDE_b_KeyFromName below is what decides. */
    names = SDL_GlobDirectory(SIDE_gs_Dir, NULL, 0, &count);
    if (names)
    {
        for (i = 0; i < count; i++)
        {
            char        full[MAX_PATH];
            uint32_t    key;
            tSideEntry* entry;

            if (!SIDE_b_KeyFromName(names[i], &key))
                continue;   /* notes, interpret.txt, spare copies */

            if (snprintf(full, sizeof(full), "%s%s",
                         SIDE_gs_Dir, names[i]) >= (int)sizeof(full))
            {
                /* The path did not fit, so the entry would name a
                   file that cannot be opened. Left with no path
                   rather than a truncated one, which is what the
                   loader checks for. */
                DBG_OutputDebugString("SIDE: path too long: %s\n", names[i]);
                entry = SIDE_p_Add(key);
                if (entry)
                    entry->path[0] = '\0';
                continue;
            }

            /* A directory can wear a key-shaped name, and the walk
               this replaced skipped directories. It knew the kind of
               each name as it went; this has to ask, so it asks here
               rather than first -- the trip to the file system is for
               the handful of names that got this far, and not for
               every file in the folder. */
            if (!SDL_GetPathInfo(full, &info)
                || info.type != SDL_PATHTYPE_FILE)
                continue;

            entry = SIDE_p_Add(key);
            if (!entry)
                continue;
            memcpy(entry->path, full, strlen(full) + 1);
        }
        SDL_free(names);
    }

    SIDE_ReadInterpretList();

    SIDE_gb_Enabled = (SIDE_gi_Count > 0);
    if (SIDE_gb_Enabled)
        DBG_OutputDebugString("SIDE: %d key(s) overridden from %s\n",
                              SIDE_gi_Count, SIDE_gs_Dir);
}


void SIDE_CloseModule(void)
{
    if (SIDE_gp_PackFile)
        fclose(SIDE_gp_PackFile);
    SIDE_gp_PackFile = NULL;
    free(SIDE_gp_Pack);
    SIDE_gp_Pack = NULL;
    SIDE_gul_PackCount = 0;
    free(SIDE_gp_Entries);
    SIDE_gp_Entries = NULL;
    SIDE_gi_Capacity = 0;
    SIDE_gi_Count = 0;
    SIDE_gb_Enabled = 0;
}


BOOL SIDE_b_Overrides(uint32_t key)
{
    if (!SIDE_gb_Enabled)
        return FALSE;
    return SIDE_p_FindPacked(key) != NULL || SIDE_p_Find(key) != NULL;
}


/* An error of the scripts, put right as it is read (the data stays the
   user's own). zone_pafeur_exec_after_rec, the laser barriers of the
   looters' caves (levels 222 and 223), asks for element 2 of a material
   no file holds, 0xB800036F, and so got none. BGE.exe has element 4 of
   0x62000F8F there. Compiled: the key, its node, the number, its node. */
static void SIDE_Correct(uint32_t key, char* data, int size)
{
    static const uint32_t wrong[4] = { 0xB800036F, 0x01000028, 2, 0x01000021 };
    static const uint32_t right[4] = { 0x62000F8F, 0x01000028, 4, 0x01000021 };
    int at;

    if (key != 0x720058EE)
        return;
    for (at = 0; at + (int)sizeof(wrong) <= size; at += 4)
    {
        if (memcmp(data + at, wrong, sizeof(wrong)) == 0)
        {
            memcpy(data + at, right, sizeof(right));
            DBG_OutputDebugString("SIDE: 0x%08x put right at %d\n", key, at);
            return;
        }
    }
}


char* SIDE_pc_ReadByKey(uint32_t key, int* sizeRet)
{
    tSideEntry* entry;
    FILE*       fh;
    long        size;
    char*       buffer;

    if (sizeRet)
        *sizeRet = 0;

    if (!SIDE_gb_Enabled)
        return NULL;

    {
        const tSidePack* packed = SIDE_p_FindPacked(key);

        if (packed)
        {
            buffer = SIDE_pc_ReadPacked(packed, sizeRet);
            if (buffer)
                SIDE_Correct(key, buffer, (int)packed->size);
            return buffer;
        }
    }

    entry = SIDE_p_Find(key);
    if (!entry || !entry->path[0])
        return NULL;        /* listed for interpreting, but no file */

    fh = fopen(entry->path, "rb");
    if (!fh)
    {
        DBG_OutputDebugString("SIDE: cannot open %s\n", entry->path);
        return NULL;
    }

    fseek(fh, 0, SEEK_END);
    size = ftell(fh);
    fseek(fh, 0, SEEK_SET);

    if (size <= 0)
    {
        fclose(fh);
        DBG_OutputDebugString("SIDE: %s is empty\n", entry->path);
        return NULL;
    }

    /* One byte over, for the same reason BIG_pc_ReadFileTmp asks for
       len + 1: a reader that runs to the end of the block and looks
       once more stays inside the allocation. */
    buffer = (char*)MEM_p_Malloc((size_t)size + 1, "a sideloaded file");
    if (!buffer)
    {
        fclose(fh);
        return NULL;
    }

    if (fread(buffer, 1, (size_t)size, fh) != (size_t)size)
    {
        fclose(fh);
        free(buffer);
        DBG_OutputDebugString("SIDE: short read on %s\n", entry->path);
        return NULL;
    }
    fclose(fh);

    buffer[size] = '\0';
    SIDE_Correct(key, buffer, (int)size);
    if (sizeRet)
        *sizeRet = (int)size;

    DBG_OutputDebugString("SIDE: 0x%08x sideloaded, %ld bytes\n", key, size);
    return buffer;
}


void SIDE_Free(char* buffer)
{
    free(buffer);
}
