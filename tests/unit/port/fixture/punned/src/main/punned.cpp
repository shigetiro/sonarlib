#include "game/punned.h"

#define PUN_X 1.5f

/* Declared as a descriptor in the build's tree: a placement read only as one, two calls down in another unit. Its
 * entry count, 0, is the descriptor's null rows. */
PunPlacement pun_placement = {PUN_X, 2.5f, 0.5f, 0, 3};

/* Declared as a descriptor: a placement only ever cast to one. */
PunPlacement pun_direct = {1.0f, 1.0f, 0.25f, 0, 4};

/* Listed, and a fault: a placement read as a descriptor whose entry count is no pointer's value. */
PunPlacement pun_counted = {1.0f, 1.0f, 0.25f, 2, 1};

s32 pun_open(void)
{
    return pun_window_open((u8 *)&pun_placement);
}

u32 pun_direct_flags(void)
{
    return ((PunDescriptor *)&pun_direct)->flags;
}

s32 pun_open_counted(void)
{
    return pun_window_open((u8 *)&pun_counted);
}

/* A node's model read through each of its views. The chunk's radius: listed, and a fault, as a model's type is the
 * data's, until port.toml's data says the model is a scene: then read as the scene's member at its bytes on the
 * console, its center[0]. The scene's center, read as the scene's own: typed by the data list as it is. */
f32 pun_chunk_radius(PunNode *node)
{
    return node->chunk->r;
}

f32 pun_scene_center(PunNode *node)
{
    return static_cast<PunScene *>(node->model)->center[0];
}

/* No finding: a table of functions read as a handler whose function is the table's second on both; its id, which
 * would meet the first's high half on the host, no code names. */
static void pun_noop(void) {}
void (*pun_handlers[2])(void) = {0, pun_noop};

static void pun_call_handler(u8 *table)
{
    ((PunHandler *)table)->fn();
}

void pun_call_handlers(void)
{
    pun_call_handler((u8 *)pun_handlers);
}

/* No finding: a union read as the word, one of its members. */
PunValue pun_value = {1.5f};

s32 pun_value_word(void)
{
    return *(s32 *)&pun_value;
}

/* No finding: a chunk's pointer read as a Ginja model, whose primary is a pointer where the chunk has a float: the
 * pointer's type is not its object's, and nothing shows which is. */
void *pun_claim(PunChunk *chunk)
{
    return ((PunGinja *)chunk)->primary;
}

/* Declared as a descriptor: a placement read as one by a descriptor's method, which reads its own flags. */
PunPlacement pun_method = {1.0f, 1.0f, 0.25f, 0, 8};

u32 PunDescriptor::flag_bits()
{
    return flags;
}

u32 pun_method_flags(void)
{
    return ((PunDescriptor *)&pun_method)->flag_bits();
}

/* No finding: a header that a tool's method reads, called on it as a tool. The method reads it only as a header, and a
 * tool's own id only a tool's. */
PunHeader pun_header = {1.0f, 2.0f, 3.0f, 5};
PunTool pun_tool = {0, 7};

u32 PunTool::tool_id()
{
    return id;
}

u32 PunTool::header_count()
{
    return ((PunHeader *)this)->count;
}

u32 pun_header_count(void)
{
    return ((PunTool *)&pun_header)->header_count() + pun_tool.tool_id();
}

/* No finding: a walker's pointer read as a flyer, across their hierarchy: the pointer's type says only that its object
 * is an actor. */
u32 pun_height(PunWalker *walker)
{
    return ((PunFlyer *)walker)->height + walker->frames;
}

/* Declared as one descriptor: words read only as one, each word's bits placed as the descriptor's member at its
 * bytes on the console. */
void *PunStatus::layout[5] = {(void *)0x439c0000, (void *)0x43200000, (void *)0x47438200, (void *)0x0, (void *)0x3};

s32 PunStatus::open()
{
    return pun_window_open((u8 *)PunStatus::layout);
}

/* No finding: nodes given back to the pool as cells, a union of which each is a member, each cell made a free link
 * in its place. */
struct PunPool {
};
static PunPool pun_pool;
static PunFreeLink *pun_free_cells;

inline void *operator new(decltype(sizeof(0)), void *where, PunPool)
{
    return where;
}

static void pun_return_cell(void *storage)
{
    PunCell *cell = static_cast<PunCell *>(storage);
    new (&cell->free, pun_pool) PunFreeLink;
    cell->free.next = pun_free_cells;
    pun_free_cells = &cell->free;
}

void pun_free_text(PunTextNode *node)
{
    pun_return_cell(node);
}

void pun_free_item(PunItemNode *node)
{
    pun_return_cell(node);
}

u32 pun_cell_length(PunCell *cell)
{
    return cell->text.length + cell->item.tag[2];
}

/* No finding: a lobby's method called on a record's bytes, which reads its object as the rows it is. */
u32 PunLobby::row_count()
{
    return ((PunSetRow *)this)->count;
}

u32 pun_set_rows(u8 *record)
{
    u8 *rows = record + 4;
    return ((PunLobby *)rows)->row_count();
}

/* Bytes of static storage a file is read into, which holds a descriptor: no finding where the host's descriptor stays
 * in it; listed, and a fault, where the host's outgrows it. */
static u8 pun_work_buffer[64];
static u8 pun_small_buffer[32];

s32 pun_work_open(void)
{
    return pun_window_open(pun_work_buffer);
}

u32 pun_small_flags(void)
{
    return ((PunDescriptor *)(pun_small_buffer + 8))->flags;
}

/* Named: a value read at the start of an entry, which on the console is its flags and on the host its vtable
 * pointer. */
PunEntry::~PunEntry() {}

void pun_entry_hide(PunEntry *entry)
{
    *(u16 *)entry |= 2;
}

/* Named: an entry passed as bytes and read at the console's count of bytes to its client, which the host puts past
 * its vtable pointer. Each call passes an entry, one of them a marked entry, whose client is the entry's. */
static s16 pun_client_of(void *entry)
{
    return *(s16 *)((char *)entry + 2);
}

s16 pun_entry_client(PunEntry *entry)
{
    return pun_client_of(entry);
}

s16 pun_marked_client(PunMarkedEntry *entry)
{
    return pun_client_of(entry);
}

/* Listed, and a fault: an entry's client and a badge's level read at the same count of bytes, members of two records
 * of no base in common, which no one name spells. */
PunBadge::~PunBadge() {}

static s16 pun_second_half(void *p)
{
    return *(s16 *)((char *)p + 2);
}

s16 pun_badge_level(PunBadge *badge)
{
    return pun_second_half(badge);
}

s16 pun_entry_half(PunEntry *entry)
{
    return pun_second_half(entry);
}

/* The override's text, which its author writes for the host: listed apart, no fault. */
u32 pun_overridden(PunPlacement *placement)
{
    return ((PunDescriptor *)placement)->flags;
}

/* Placed by the host's compiler, the retyped objects read as the console reads them; the walks step past each row by
 * the host's size of one; the chunk's radius read as the scene's member the console reads there; and an entry's
 * client read by its name. */
extern "C" int pun_run(void)
{
    PunRow rows[3] = {{"a", 1}, {"b", 2}, {"c", 4}};
    PunStatus status;
    PunScene scene = {{0, 0, 0, 0, 0, 0}, {2.0f, 3.0f, 4.0f}, 5.0f};
    PunNode node;
    PunEntry entry;
    PunMarkedEntry marked;
    node.flags = 0;
    node.model = &scene;
    entry.flags = 1;
    entry.client = 9;
    marked.client = 11;
    pun_entry_hide(&entry);
    return pun_open() == 13 && pun_direct_flags() == 4 && pun_method_flags() == 8 && pun_header_count() == 12 &&
           pun_count_rows((u8 *)rows, 3) == 7 && status.open() == 13 && pun_work_open() == 0 &&
           pun_chunk_radius(&node) == 2.0f && entry.flags == 3 && pun_entry_client(&entry) == 9 &&
           pun_marked_client(&marked) == 11;
}
