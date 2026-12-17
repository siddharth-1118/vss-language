#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "value.h"
#include "env.h"
#include "ast.h"
#include "object.h"
#include "explorer.h"
#include "pqc.h"

// Helper to duplicate string safely
static char *safe_strdup(const char *s) {
    if (!s) return NULL;
    char *dup = malloc(strlen(s) + 1);
    if (dup) {
        strcpy(dup, s);
    }
    return dup;
}

// ─────────────────────────────────────────────────────────────────────────────
// Generational / Trial-Decrement Cycle-Detecting Garbage Collector
// ─────────────────────────────────────────────────────────────────────────────
enum {
    VSS_GC_BLACK = 0, // In use or free
    VSS_GC_GRAY  = 1, // Possible member of cycle
    VSS_GC_WHITE = 2, // Member of garbage cycle
    VSS_GC_PURPLE = 3 // Possible root of cycle
};

typedef struct {
    VSS_ValueType type;
    void *ptr;
} VSS_GCRoot;

static VSS_THREAD_LOCAL VSS_GCRoot *gc_roots = NULL;
static VSS_THREAD_LOCAL size_t gc_roots_count = 0;
static VSS_THREAD_LOCAL size_t gc_roots_capacity = 0;
static VSS_THREAD_LOCAL bool gc_collecting = false;

static bool gc_is_container(VSS_Value v) {
    return v.type == VSS_VAL_LIST || v.type == VSS_VAL_MAP ||
           v.type == VSS_VAL_INSTANCE || v.type == VSS_VAL_CLOSURE ||
           v.type == VSS_VAL_CLASS || v.type == VSS_VAL_BOUND_NATIVE;
}

static int *gc_get_ref_count(VSS_Value v) {
    if (v.type == VSS_VAL_LIST) return &v.as.list->ref_count;
    if (v.type == VSS_VAL_MAP) return &v.as.map->ref_count;
    if (v.type == VSS_VAL_INSTANCE) return &v.as.instance->ref_count;
    if (v.type == VSS_VAL_CLOSURE) return &v.as.closure->ref_count;
    if (v.type == VSS_VAL_CLASS) return &v.as.klass->ref_count;
    if (v.type == VSS_VAL_BOUND_NATIVE) return &v.as.bound_native->ref_count;
    return NULL;
}

static int *gc_get_gc_refs(VSS_Value v) {
    if (v.type == VSS_VAL_LIST) return &v.as.list->gc_refs;
    if (v.type == VSS_VAL_MAP) return &v.as.map->gc_refs;
    if (v.type == VSS_VAL_INSTANCE) return &v.as.instance->gc_refs;
    if (v.type == VSS_VAL_CLOSURE) return &v.as.closure->gc_refs;
    if (v.type == VSS_VAL_CLASS) return &v.as.klass->gc_refs;
    if (v.type == VSS_VAL_BOUND_NATIVE) return &v.as.bound_native->gc_refs;
    return NULL;
}

static uint8_t *gc_get_color(VSS_Value v) {
    if (v.type == VSS_VAL_LIST) return &v.as.list->gc_color;
    if (v.type == VSS_VAL_MAP) return &v.as.map->gc_color;
    if (v.type == VSS_VAL_INSTANCE) return &v.as.instance->gc_color;
    if (v.type == VSS_VAL_CLOSURE) return &v.as.closure->gc_color;
    if (v.type == VSS_VAL_CLASS) return &v.as.klass->gc_color;
    if (v.type == VSS_VAL_BOUND_NATIVE) return &v.as.bound_native->gc_color;
    return NULL;
}

static bool *gc_get_buffered(VSS_Value v) {
    if (v.type == VSS_VAL_LIST) return &v.as.list->gc_buffered;
    if (v.type == VSS_VAL_MAP) return &v.as.map->gc_buffered;
    if (v.type == VSS_VAL_INSTANCE) return &v.as.instance->gc_buffered;
    if (v.type == VSS_VAL_CLOSURE) return &v.as.closure->gc_buffered;
    if (v.type == VSS_VAL_CLASS) return &v.as.klass->gc_buffered;
    if (v.type == VSS_VAL_BOUND_NATIVE) return &v.as.bound_native->gc_buffered;
    return NULL;
}

static void *gc_get_ptr(VSS_Value v) {
    if (v.type == VSS_VAL_LIST) return v.as.list;
    if (v.type == VSS_VAL_MAP) return v.as.map;
    if (v.type == VSS_VAL_INSTANCE) return v.as.instance;
    if (v.type == VSS_VAL_CLOSURE) return v.as.closure;
    if (v.type == VSS_VAL_CLASS) return v.as.klass;
    if (v.type == VSS_VAL_BOUND_NATIVE) return v.as.bound_native;
    return NULL;
}

static void gc_possible_root(VSS_Value v) {
    if (gc_collecting || !gc_is_container(v)) return;
    bool *buffered = gc_get_buffered(v);
    uint8_t *color = gc_get_color(v);
    *color = VSS_GC_PURPLE;
    if (!*buffered) {
        *buffered = true;
        if (gc_roots_count >= gc_roots_capacity) {
            size_t new_cap = gc_roots_capacity == 0 ? 64 : gc_roots_capacity * 2;
            VSS_GCRoot *new_arr = (VSS_GCRoot *)realloc(gc_roots, new_cap * sizeof(VSS_GCRoot));
            if (!new_arr) return;
            gc_roots = new_arr;
            gc_roots_capacity = new_cap;
        }
        gc_roots[gc_roots_count].type = v.type;
        gc_roots[gc_roots_count].ptr = gc_get_ptr(v);
        gc_roots_count++;
    }
}

static void gc_clear_root_entry(void *ptr);

static void gc_unbuffer(void *ptr) {
    if (gc_collecting) {
        gc_clear_root_entry(ptr);
        return;
    }
    for (size_t i = 0; i < gc_roots_count; i++) {
        if (gc_roots[i].ptr == ptr) {
            gc_roots[i] = gc_roots[--gc_roots_count];
            return;
        }
    }
}

void vss_gc_possible_root_val(VSS_Value v) {
    gc_possible_root(v);
    if (gc_roots_count >= 256) vss_gc_collect();
}

void vss_gc_unbuffer_ptr(void *ptr) {
    gc_unbuffer(ptr);
}

typedef void (*GCChildFn)(VSS_Value child);

static void gc_for_each_child(VSS_Value v, GCChildFn fn) {
    if (v.type == VSS_VAL_LIST && v.as.list) {
        for (size_t i = 0; i < v.as.list->count; i++) {
            if (gc_is_container(v.as.list->items[i])) {
                fn(v.as.list->items[i]);
            }
        }
    } else if (v.type == VSS_VAL_MAP && v.as.map) {
        for (size_t i = 0; i < v.as.map->count; i++) {
            if (gc_is_container(v.as.map->entries[i].value)) {
                fn(v.as.map->entries[i].value);
            }
        }
    } else if (v.type == VSS_VAL_INSTANCE && v.as.instance) {
        if (v.as.instance->klass) {
            VSS_Value kval;
            kval.type = VSS_VAL_CLASS;
            kval.as.klass = v.as.instance->klass;
            fn(kval);
        }
        if (v.as.instance->fields) {
            VSS_Value fval;
            fval.type = VSS_VAL_MAP;
            fval.as.map = v.as.instance->fields;
            fn(fval);
        }
    } else if (v.type == VSS_VAL_CLASS && v.as.klass) {
        if (v.as.klass->parent) {
            VSS_Value pval;
            pval.type = VSS_VAL_CLASS;
            pval.as.klass = v.as.klass->parent;
            fn(pval);
        }
        if (v.as.klass->methods) {
            VSS_Value mval;
            mval.type = VSS_VAL_MAP;
            mval.as.map = v.as.klass->methods;
            fn(mval);
        }
    } else if (v.type == VSS_VAL_CLOSURE && v.as.closure) {
        if (gc_is_container(v.as.closure->receiver)) {
            fn(v.as.closure->receiver);
        }
        if (gc_is_container(v.as.closure->module_ns)) {
            fn(v.as.closure->module_ns);
        }
    } else if (v.type == VSS_VAL_BOUND_NATIVE && v.as.bound_native) {
        if (gc_is_container(v.as.bound_native->receiver)) {
            fn(v.as.bound_native->receiver);
        }
    }
}

static void gc_mark_gray(VSS_Value v) {
    uint8_t *color = gc_get_color(v);
    int *grefs = gc_get_gc_refs(v);
    if (*color != VSS_GC_GRAY) {
        *color = VSS_GC_GRAY;
        *grefs = *gc_get_ref_count(v);
        gc_for_each_child(v, gc_mark_gray);
    }
}

static void gc_decrement_child_refs(VSS_Value child) {
    int *grefs = gc_get_gc_refs(child);
    if (grefs) (*grefs)--;
}

static void gc_subtract_internal_refs(VSS_Value v) {
    uint8_t *color = gc_get_color(v);
    // Use gc_buffered temporarily? No, use a separate pass via recursion with a visited flag?
    // Even simpler: mark_gray already initialized gc_refs = ref_count for all reachable nodes.
    // To subtract each edge exactly once, we can do it during a GRAY -> GRAY_SCANNED or
    // use bit 0x80 on gc_color!
    if ((*color & 0x0F) == VSS_GC_GRAY && !(*color & 0x80)) {
        *color |= 0x80;
        gc_for_each_child(v, gc_decrement_child_refs);
        gc_for_each_child(v, gc_subtract_internal_refs);
    }
}

static void gc_scan_black(VSS_Value v) {
    uint8_t *color = gc_get_color(v);
    if ((*color & 0x0F) != VSS_GC_BLACK) {
        *color = VSS_GC_BLACK;
        gc_for_each_child(v, gc_scan_black);
    }
}

static void gc_scan(VSS_Value v) {
    uint8_t *color = gc_get_color(v);
    if ((*color & 0x0F) == VSS_GC_GRAY) {
        int *grefs = gc_get_gc_refs(v);
        if (*grefs > 0) {
            gc_scan_black(v);
        } else {
            *color = VSS_GC_WHITE;
            gc_for_each_child(v, gc_scan);
        }
    }
}

static VSS_THREAD_LOCAL size_t gc_collected_count = 0;

static void gc_clear_root_entry(void *ptr) {
    for (size_t i = 0; i < gc_roots_count; i++) {
        if (gc_roots[i].ptr == ptr) {
            gc_roots[i].ptr = NULL;
        }
    }
}

typedef struct {
    VSS_ValueType type;
    void *ptr;
} VssWhiteNode;

static VSS_THREAD_LOCAL VssWhiteNode *g_white_nodes = NULL;
static VSS_THREAD_LOCAL size_t g_white_count = 0;
static VSS_THREAD_LOCAL size_t g_white_cap = 0;

static void gc_gather_white(VSS_Value v) {
    uint8_t *color = gc_get_color(v);
    if ((*color & 0x0F) == VSS_GC_WHITE && !(*color & 0x40)) {
        *color |= 0x40;
        *gc_get_buffered(v) = false;
        gc_clear_root_entry(gc_get_ptr(v));
        if (g_white_count >= g_white_cap) {
            size_t nc = g_white_cap == 0 ? 64 : g_white_cap * 2;
            VssWhiteNode *na = (VssWhiteNode *)realloc(g_white_nodes, nc * sizeof(VssWhiteNode));
            if (na) {
                g_white_nodes = na;
                g_white_cap = nc;
            }
        }
        if (g_white_count < g_white_cap) {
            g_white_nodes[g_white_count].type = v.type;
            g_white_nodes[g_white_count].ptr = gc_get_ptr(v);
            g_white_count++;
        }
        gc_for_each_child(v, gc_gather_white);
    }
}

static void gc_release_external_from_white_node(VSS_Value v) {
    if (v.type == VSS_VAL_LIST && v.as.list) {
        for (size_t i = 0; i < v.as.list->count; i++) {
            VSS_Value child = v.as.list->items[i];
            if (!gc_is_container(child) || (*gc_get_color(child) & 0x0F) == VSS_GC_BLACK) {
                vss_value_release(child);
            }
        }
    } else if (v.type == VSS_VAL_MAP && v.as.map) {
        for (size_t i = 0; i < v.as.map->count; i++) {
            VSS_Value child = v.as.map->entries[i].value;
            if (!gc_is_container(child) || (*gc_get_color(child) & 0x0F) == VSS_GC_BLACK) {
                vss_value_release(child);
            }
        }
    } else if (v.type == VSS_VAL_INSTANCE && v.as.instance) {
        if (v.as.instance->klass) {
            VSS_Value kval;
            kval.type = VSS_VAL_CLASS;
            kval.as.klass = v.as.instance->klass;
            if ((*gc_get_color(kval) & 0x0F) == VSS_GC_BLACK) {
                vss_value_release(kval);
            }
        }
        if (v.as.instance->fields) {
            VSS_Value fval;
            fval.type = VSS_VAL_MAP;
            fval.as.map = v.as.instance->fields;
            if ((*gc_get_color(fval) & 0x0F) == VSS_GC_BLACK) {
                vss_value_release(fval);
            }
        }
    } else if (v.type == VSS_VAL_CLASS && v.as.klass) {
        if (v.as.klass->parent) {
            VSS_Value pval;
            pval.type = VSS_VAL_CLASS;
            pval.as.klass = v.as.klass->parent;
            if ((*gc_get_color(pval) & 0x0F) == VSS_GC_BLACK) {
                vss_value_release(pval);
            }
        }
        if (v.as.klass->methods) {
            VSS_Value mval;
            mval.type = VSS_VAL_MAP;
            mval.as.map = v.as.klass->methods;
            if ((*gc_get_color(mval) & 0x0F) == VSS_GC_BLACK) {
                vss_value_release(mval);
            }
        }
    } else if (v.type == VSS_VAL_CLOSURE && v.as.closure) {
        VSS_ObjClosure *cls = v.as.closure;
        if (!gc_is_container(cls->receiver) || (*gc_get_color(cls->receiver) & 0x0F) == VSS_GC_BLACK) {
            vss_value_release(cls->receiver);
        }
        if (!gc_is_container(cls->module_ns) || (*gc_get_color(cls->module_ns) & 0x0F) == VSS_GC_BLACK) {
            vss_value_release(cls->module_ns);
        }
    } else if (v.type == VSS_VAL_BOUND_NATIVE && v.as.bound_native) {
        VSS_Value recv = v.as.bound_native->receiver;
        if (!gc_is_container(recv) || (*gc_get_color(recv) & 0x0F) == VSS_GC_BLACK) {
            vss_value_release(recv);
        }
    }
}

static void gc_free_white_node(VSS_Value v) {
    if (v.type == VSS_VAL_LIST && v.as.list) {
        free(v.as.list->items);
        free(v.as.list);
        gc_collected_count++;
    } else if (v.type == VSS_VAL_MAP && v.as.map) {
        for (size_t i = 0; i < v.as.map->count; i++) {
            free(v.as.map->entries[i].key);
        }
        free(v.as.map->entries);
        free(v.as.map);
        gc_collected_count++;
    } else if (v.type == VSS_VAL_INSTANCE && v.as.instance) {
        free(v.as.instance);
        gc_collected_count++;
    } else if (v.type == VSS_VAL_CLASS && v.as.klass) {
        free(v.as.klass->name);
        free(v.as.klass);
        gc_collected_count++;
    } else if (v.type == VSS_VAL_CLOSURE && v.as.closure) {
        VSS_ObjClosure *cls = v.as.closure;
        vss_function_release(cls->function);
        if (cls->upvalue_count > 0) {
            for (int i = 0; i < cls->upvalue_count; i++) {
                if (cls->upvalues[i]) {
                    vss_upvalue_release(cls->upvalues[i]);
                }
            }
            free(cls->upvalues);
        }
        free(cls);
        gc_collected_count++;
    } else if (v.type == VSS_VAL_BOUND_NATIVE && v.as.bound_native) {
        free(v.as.bound_native->name);
        free(v.as.bound_native);
        gc_collected_count++;
    }
}

size_t vss_gc_collect(void) {
    if (gc_collecting || gc_roots_count == 0) return 0;
    gc_collecting = true;
    gc_collected_count = 0;

    // 1. Mark roots gray and initialize gc_refs
    for (size_t i = 0; i < gc_roots_count; i++) {
        VSS_Value v;
        v.type = gc_roots[i].type;
        v.as.list = (VSS_ValList *)gc_roots[i].ptr;
        uint8_t *color = gc_get_color(v);
        if ((*color & 0x0F) == VSS_GC_PURPLE) {
            gc_mark_gray(v);
        } else {
            *gc_get_buffered(v) = false;
        }
    }

    // 2. Subtract internal reference counts
    for (size_t i = 0; i < gc_roots_count; i++) {
        VSS_Value v;
        v.type = gc_roots[i].type;
        v.as.list = (VSS_ValList *)gc_roots[i].ptr;
        if ((*gc_get_color(v) & 0x0F) == VSS_GC_GRAY) {
            gc_subtract_internal_refs(v);
        }
    }

    // 3. Scan for external references (gc_refs > 0 -> black, else -> white)
    for (size_t i = 0; i < gc_roots_count; i++) {
        VSS_Value v;
        v.type = gc_roots[i].type;
        v.as.list = (VSS_ValList *)gc_roots[i].ptr;
        gc_scan(v);
    }

    // 4. Gather all white nodes before releasing or freeing anything
    g_white_count = 0;
    for (size_t i = 0; i < gc_roots_count; i++) {
        if (!gc_roots[i].ptr) continue;
        VSS_Value v;
        v.type = gc_roots[i].type;
        v.as.list = (VSS_ValList *)gc_roots[i].ptr;
        if (*gc_get_buffered(v)) {
            gc_gather_white(v);
        }
    }

    // 5. Release non-white references held by white nodes while all white nodes are still alive
    for (size_t i = 0; i < g_white_count; i++) {
        VSS_Value v;
        v.type = g_white_nodes[i].type;
        v.as.list = (VSS_ValList *)g_white_nodes[i].ptr;
        gc_release_external_from_white_node(v);
    }

    // 6. Free every white node in a flat pass without touching sibling pointers
    for (size_t i = 0; i < g_white_count; i++) {
        VSS_Value v;
        v.type = g_white_nodes[i].type;
        v.as.list = (VSS_ValList *)g_white_nodes[i].ptr;
        gc_free_white_node(v);
    }
    free(g_white_nodes);
    g_white_nodes = NULL;
    g_white_count = 0;
    g_white_cap = 0;

    // Clear buffered flag on any surviving non-white roots before resetting gc_roots_count
    for (size_t i = 0; i < gc_roots_count; i++) {
        if (!gc_roots[i].ptr) continue;
        VSS_Value v;
        v.type = gc_roots[i].type;
        v.as.list = (VSS_ValList *)gc_roots[i].ptr;
        *gc_get_buffered(v) = false;
    }

    gc_roots_count = 0;
    free(gc_roots);
    gc_roots = NULL;
    gc_roots_capacity = 0;
    gc_collecting = false;
    return gc_collected_count;
}

void vss_gc_thread_cleanup(void) {
    if (gc_collecting) return;
    vss_gc_collect();
    if (!gc_collecting) {
        free(gc_roots);
        gc_roots = NULL;
        gc_roots_count = 0;
        gc_roots_capacity = 0;
        free(g_white_nodes);
        g_white_nodes = NULL;
        g_white_count = 0;
        g_white_cap = 0;
    }
}

VSS_Value vss_value_new_number(double n) {
    VSS_Value v;
    v.type = VSS_VAL_NUMBER;
    v.as.number = n;
    return v;
}

VSS_Value vss_value_new_string(const char *s) {
    VSS_Value v;
    v.type = VSS_VAL_STRING;
    v.as.string = malloc(sizeof(VSS_ValString));
    v.as.string->ref_count = 1;
    v.as.string->chars = safe_strdup(s);
    return v;
}

VSS_Value vss_value_new_bool(bool b) {
    VSS_Value v;
    v.type = VSS_VAL_BOOL;
    v.as.boolean = b;
    return v;
}

VSS_Value vss_value_new_empty(void) {
    VSS_Value v;
    v.type = VSS_VAL_EMPTY;
    return v;
}

VSS_Value vss_value_new_list(void) {
    VSS_Value v;
    v.type = VSS_VAL_LIST;
    v.as.list = malloc(sizeof(VSS_ValList));
    v.as.list->ref_count = 1;
    v.as.list->gc_refs = 0;
    v.as.list->gc_color = VSS_GC_BLACK;
    v.as.list->gc_buffered = false;
    v.as.list->items = NULL;
    v.as.list->count = 0;
    v.as.list->capacity = 0;
    return v;
}

VSS_Value vss_value_new_map(void) {
    VSS_Value v;
    v.type = VSS_VAL_MAP;
    v.as.map = malloc(sizeof(VSS_ValMap));
    v.as.map->ref_count = 1;
    v.as.map->gc_refs = 0;
    v.as.map->gc_color = VSS_GC_BLACK;
    v.as.map->gc_buffered = false;
    v.as.map->entries = NULL;
    v.as.map->count = 0;
    v.as.map->capacity = 0;
    return v;
}

VSS_Value vss_value_new_buffer(size_t size) {
    VSS_Value v;
    v.type = VSS_VAL_BUFFER;
    v.as.buffer = malloc(sizeof(VSS_ValBuffer));
    if (!v.as.buffer) {
        return vss_value_new_empty();
    }
    v.as.buffer->ref_count = 1;
    v.as.buffer->size = size;
    v.as.buffer->capacity = size < 16 ? 16 : size;
    v.as.buffer->data = calloc(v.as.buffer->capacity, 1);
    if (!v.as.buffer->data) {
        free(v.as.buffer);
        return vss_value_new_empty();
    }
    v.as.buffer->is_secret = false;
    return v;
}

VSS_Value vss_value_new_secret_buffer(size_t size) {
    VSS_Value v = vss_value_new_buffer(size);
    if (v.as.buffer) {
        v.as.buffer->is_secret = true;
    }
    return v;
}

VSS_Value vss_value_new_buffer_from_data(const uint8_t *data, size_t size) {
    VSS_Value v = vss_value_new_buffer(size);
    if (data && size > 0 && v.as.buffer->data) {
        memcpy(v.as.buffer->data, data, size);
    }
    return v;
}

VSS_Value vss_value_new_task(char **params, struct VSS_Expr **defaults, size_t param_count, size_t min_param_count, bool has_gather, struct VSS_Stmt **body, size_t body_count, struct VSS_Env *closure) {
    VSS_Value v;
    v.type = VSS_VAL_TASK;
    v.as.task = malloc(sizeof(VSS_ValTask));
    v.as.task->ref_count = 1;
    v.as.task->param_count = param_count;
    v.as.task->min_param_count = min_param_count;
    v.as.task->has_gather = has_gather;
    v.as.task->params = malloc(sizeof(char*) * param_count);
    v.as.task->defaults = defaults ? malloc(sizeof(struct VSS_Expr*) * param_count) : NULL;
    for (size_t i = 0; i < param_count; i++) {
        v.as.task->params[i] = safe_strdup(params[i]);
        if (v.as.task->defaults) {
            v.as.task->defaults[i] = defaults ? defaults[i] : NULL;
        }
    }
    
    v.as.task->body_count = body_count;
    v.as.task->body = malloc(sizeof(struct VSS_Stmt*) * body_count);
    for (size_t i = 0; i < body_count; i++) {
        v.as.task->body[i] = body[i]; // Statements are owned by AST
    }
    
    v.as.task->closure = closure;
    if (closure) {
        vss_env_retain(closure);
    }
    
    return v;
}

VSS_Value vss_value_new_native(VSS_NativeFnPtr func) {
    VSS_Value v;
    v.type = VSS_VAL_NATIVE;
    v.as.native = func;
    return v;
}

VSS_Value vss_value_new_closure(VSS_ObjClosure *closure) {
    VSS_Value v;
    v.type = VSS_VAL_CLOSURE;
    v.as.closure = closure;
    return v;
}

VSS_Value vss_value_new_function(VSS_ObjFunction *func) {
    VSS_Value v;
    v.type = VSS_VAL_FUNCTION;
    v.as.function = func;
    return v;
}

VSS_Value vss_value_new_class(const char *name, VSS_ObjClass *parent) {
    VSS_ObjClass *klass = malloc(sizeof(VSS_ObjClass));
    klass->ref_count = 1;
    klass->gc_refs = 0;
    klass->gc_color = VSS_GC_BLACK;
    klass->gc_buffered = false;
    klass->name = safe_strdup(name);
    klass->parent = parent;
    if (parent) {
        parent->ref_count++;
    }
    VSS_Value m = vss_value_new_map();
    klass->methods = m.as.map;
    klass->methods->ref_count++;
    vss_value_release(m);
    
    VSS_Value val;
    val.type = VSS_VAL_CLASS;
    val.as.klass = klass;
    return val;
}

VSS_Value vss_value_new_instance(VSS_ObjClass *klass) {
    VSS_ObjInstance *inst = malloc(sizeof(VSS_ObjInstance));
    inst->ref_count = 1;
    inst->gc_refs = 0;
    inst->gc_color = VSS_GC_BLACK;
    inst->gc_buffered = false;
    inst->klass = klass;
    if (klass) {
        klass->ref_count++;
    }
    VSS_Value m = vss_value_new_map();
    inst->fields = m.as.map;
    inst->fields->ref_count++;
    vss_value_release(m);
    
    VSS_Value val;
    val.type = VSS_VAL_INSTANCE;
    val.as.instance = inst;
    return val;
}

VSS_Value vss_value_new_enum(const char *name) {
    VSS_ObjEnum *enm = malloc(sizeof(VSS_ObjEnum));
    enm->ref_count = 1;
    enm->name = safe_strdup(name);
    VSS_Value m = vss_value_new_map();
    enm->members = m.as.map;
    enm->members->ref_count++;
    vss_value_release(m);
    
    VSS_Value val;
    val.type = VSS_VAL_ENUM;
    val.as.enm = enm;
    return val;
}

VSS_Value vss_value_new_enum_val(const char *enum_name, const char *member_name, int value) {
    VSS_ObjEnumVal *enm_val = malloc(sizeof(VSS_ObjEnumVal));
    enm_val->ref_count = 1;
    enm_val->enum_name = safe_strdup(enum_name);
    enm_val->member_name = safe_strdup(member_name);
    enm_val->value = value;
    
    VSS_Value val;
    val.type = VSS_VAL_ENUM_VAL;
    val.as.enm_val = enm_val;
    return val;
}

VSS_Value vss_value_new_bound_native(VSS_Value receiver, VSS_NativeFnPtr method, const char *name) {
    VSS_ObjBoundNative *bn = malloc(sizeof(VSS_ObjBoundNative));
    if (!bn) {
        return vss_value_new_empty();
    }
    char *name_copy = safe_strdup(name ? name : "native");
    if (!name_copy) {
        free(bn);
        return vss_value_new_empty();
    }
    bn->ref_count = 1;
    bn->gc_refs = 0;
    bn->gc_color = VSS_GC_BLACK;
    bn->gc_buffered = false;
    bn->receiver = receiver;
    vss_value_retain(receiver);
    bn->method = method;
    bn->name = name_copy;

    VSS_Value val;
    val.type = VSS_VAL_BOUND_NATIVE;
    val.as.bound_native = bn;
    return val;
}

void vss_value_retain(VSS_Value v) {
    switch (v.type) {
        case VSS_VAL_STRING:
            v.as.string->ref_count++;
            break;
        case VSS_VAL_LIST:
            v.as.list->ref_count++;
            break;
        case VSS_VAL_MAP:
            v.as.map->ref_count++;
            break;
        case VSS_VAL_TASK:
            v.as.task->ref_count++;
            break;
        case VSS_VAL_CLOSURE:
            vss_closure_retain(v.as.closure);
            break;
        case VSS_VAL_FUNCTION:
            vss_function_retain(v.as.function);
            break;
        case VSS_VAL_CLASS:
            v.as.klass->ref_count++;
            break;
        case VSS_VAL_INSTANCE:
            v.as.instance->ref_count++;
            break;
        case VSS_VAL_ENUM:
            v.as.enm->ref_count++;
            break;
        case VSS_VAL_ENUM_VAL:
            v.as.enm_val->ref_count++;
            break;
        case VSS_VAL_BUFFER:
            v.as.buffer->ref_count++;
            break;
        case VSS_VAL_BOUND_NATIVE:
            v.as.bound_native->ref_count++;
            break;
        default:
            break;
    }
}

void vss_value_release(VSS_Value v) {
    switch (v.type) {
        case VSS_VAL_STRING:
            v.as.string->ref_count--;
            if (v.as.string->ref_count == 0) {
                free(v.as.string->chars);
                free(v.as.string);
            }
            break;
        case VSS_VAL_LIST:
            v.as.list->ref_count--;
            if (v.as.list->ref_count == 0) {
                if (v.as.list->gc_buffered) gc_unbuffer(v.as.list);
                for (size_t i = 0; i < v.as.list->count; i++) {
                    vss_value_release(v.as.list->items[i]);
                }
                free(v.as.list->items);
                free(v.as.list);
            } else {
                gc_possible_root(v);
                if (gc_roots_count >= 256) vss_gc_collect();
            }
            break;
        case VSS_VAL_MAP:
            v.as.map->ref_count--;
            if (v.as.map->ref_count == 0) {
                if (v.as.map->gc_buffered) gc_unbuffer(v.as.map);
                for (size_t i = 0; i < v.as.map->count; i++) {
                    free(v.as.map->entries[i].key);
                    vss_value_release(v.as.map->entries[i].value);
                }
                free(v.as.map->entries);
                free(v.as.map);
            } else {
                gc_possible_root(v);
                if (gc_roots_count >= 256) vss_gc_collect();
            }
            break;
        case VSS_VAL_TASK:
            v.as.task->ref_count--;
            if (v.as.task->ref_count == 0) {
                for (size_t i = 0; i < v.as.task->param_count; i++) {
                    free(v.as.task->params[i]);
                }
                free(v.as.task->params);
                if (v.as.task->defaults) free(v.as.task->defaults);
                free(v.as.task->body);
                if (v.as.task->closure) {
                    vss_env_release(v.as.task->closure);
                }
                free(v.as.task);
            }
            break;
        case VSS_VAL_CLOSURE:
            vss_closure_release(v.as.closure);
            break;
        case VSS_VAL_FUNCTION:
            vss_function_release(v.as.function);
            break;
        case VSS_VAL_CLASS:
            v.as.klass->ref_count--;
            if (v.as.klass->ref_count == 0) {
                if (v.as.klass->gc_buffered) gc_unbuffer(v.as.klass);
                free(v.as.klass->name);
                if (v.as.klass->parent) {
                    VSS_Value pval;
                    pval.type = VSS_VAL_CLASS;
                    pval.as.klass = v.as.klass->parent;
                    vss_value_release(pval);
                }
                if (v.as.klass->methods) {
                    VSS_Value mval;
                    mval.type = VSS_VAL_MAP;
                    mval.as.map = v.as.klass->methods;
                    vss_value_release(mval);
                }
                free(v.as.klass);
            } else {
                gc_possible_root(v);
                if (gc_roots_count >= 256) vss_gc_collect();
            }
            break;
        case VSS_VAL_INSTANCE:
            v.as.instance->ref_count--;
            if (v.as.instance->ref_count == 0) {
                if (v.as.instance->gc_buffered) gc_unbuffer(v.as.instance);
                if (v.as.instance->klass) {
                    VSS_Value kval;
                    kval.type = VSS_VAL_CLASS;
                    kval.as.klass = v.as.instance->klass;
                    vss_value_release(kval);
                }
                if (v.as.instance->fields) {
                    VSS_Value fval;
                    fval.type = VSS_VAL_MAP;
                    fval.as.map = v.as.instance->fields;
                    vss_value_release(fval);
                }
                free(v.as.instance);
            } else {
                gc_possible_root(v);
                if (gc_roots_count >= 256) vss_gc_collect();
            }
            break;
        case VSS_VAL_ENUM:
            v.as.enm->ref_count--;
            if (v.as.enm->ref_count == 0) {
                free(v.as.enm->name);
                if (v.as.enm->members) {
                    VSS_Value mval;
                    mval.type = VSS_VAL_MAP;
                    mval.as.map = v.as.enm->members;
                    vss_value_release(mval);
                }
                free(v.as.enm);
            }
            break;
        case VSS_VAL_ENUM_VAL:
            v.as.enm_val->ref_count--;
            if (v.as.enm_val->ref_count == 0) {
                free(v.as.enm_val->enum_name);
                free(v.as.enm_val->member_name);
                free(v.as.enm_val);
            }
            break;
        case VSS_VAL_BUFFER:
            v.as.buffer->ref_count--;
            if (v.as.buffer->ref_count == 0) {
                if (v.as.buffer->data) {
                    if (v.as.buffer->is_secret) {
                        vss_secure_zero(v.as.buffer->data, v.as.buffer->capacity);
                    }
                    free(v.as.buffer->data);
                }
                free(v.as.buffer);
            }
            break;
        case VSS_VAL_BOUND_NATIVE:
            v.as.bound_native->ref_count--;
            if (v.as.bound_native->ref_count == 0) {
                if (v.as.bound_native->gc_buffered) gc_unbuffer(v.as.bound_native);
                vss_value_release(v.as.bound_native->receiver);
                free(v.as.bound_native->name);
                free(v.as.bound_native);
            } else {
                gc_possible_root(v);
                if (gc_roots_count >= 256) vss_gc_collect();
            }
            break;
        default:
            break;
    }
}

static bool vss_value_same_as_depth(VSS_Value a, VSS_Value b, int depth) {
    if (depth > 256) return false;
    if (a.type != b.type) return false;
    switch (a.type) {
        case VSS_VAL_NUMBER:
            return a.as.number == b.as.number;
        case VSS_VAL_STRING:
            return strcmp(a.as.string->chars, b.as.string->chars) == 0;
        case VSS_VAL_BOOL:
            return a.as.boolean == b.as.boolean;
        case VSS_VAL_EMPTY:
            return true;
        case VSS_VAL_LIST:
            if (a.as.list == b.as.list) return true;
            if (a.as.list->count != b.as.list->count) return false;
            for (size_t i = 0; i < a.as.list->count; i++) {
                if (!vss_value_same_as_depth(a.as.list->items[i], b.as.list->items[i], depth + 1)) return false;
            }
            return true;
        case VSS_VAL_MAP:
            if (a.as.map == b.as.map) return true;
            if (a.as.map->count != b.as.map->count) return false;
            for (size_t i = 0; i < a.as.map->count; i++) {
                // Find matching key in b
                bool found = false;
                for (size_t j = 0; j < b.as.map->count; j++) {
                    if (strcmp(a.as.map->entries[i].key, b.as.map->entries[j].key) == 0) {
                        if (!vss_value_same_as_depth(a.as.map->entries[i].value, b.as.map->entries[j].value, depth + 1)) {
                            return false;
                        }
                        found = true;
                        break;
                    }
                }
                if (!found) return false;
            }
            return true;
        case VSS_VAL_TASK:
            return a.as.task == b.as.task;
        case VSS_VAL_NATIVE:
            return a.as.native == b.as.native;
        case VSS_VAL_CLOSURE:
            return a.as.closure == b.as.closure;
        case VSS_VAL_FUNCTION:
            return a.as.function == b.as.function;
        case VSS_VAL_CLASS:
            return a.as.klass == b.as.klass;
        case VSS_VAL_INSTANCE:
            return a.as.instance == b.as.instance;
        case VSS_VAL_ENUM:
            return a.as.enm == b.as.enm;
        case VSS_VAL_ENUM_VAL:
            return (strcmp(a.as.enm_val->enum_name, b.as.enm_val->enum_name) == 0 &&
                    strcmp(a.as.enm_val->member_name, b.as.enm_val->member_name) == 0);
        case VSS_VAL_BUFFER:
            if (a.as.buffer == b.as.buffer) return true;
            if (a.as.buffer->is_secret != b.as.buffer->is_secret) return false;
            if (a.as.buffer->size != b.as.buffer->size) return false;
            if (a.as.buffer->is_secret || b.as.buffer->is_secret) {
                return vss_ct_memeq(a.as.buffer->data, b.as.buffer->data, a.as.buffer->size);
            }
            return memcmp(a.as.buffer->data, b.as.buffer->data, a.as.buffer->size) == 0;
        case VSS_VAL_BOUND_NATIVE:
            return (a.as.bound_native->method == b.as.bound_native->method &&
                    vss_value_same_as_depth(a.as.bound_native->receiver, b.as.bound_native->receiver, depth + 1));
    }
    return false;
}

bool vss_value_same_as(VSS_Value a, VSS_Value b) {
    return vss_value_same_as_depth(a, b, 0);
}

bool vss_value_matches_type(VSS_Value v, const char *tname) {
    if (!tname) return false;
    if (strcmp(tname, "number") == 0 || strcmp(tname, "decimal") == 0 ||
        strcmp(tname, "int") == 0 || strcmp(tname, "float") == 0) {
        return v.type == VSS_VAL_NUMBER;
    }
    if (strcmp(tname, "text") == 0 || strcmp(tname, "string") == 0) {
        return v.type == VSS_VAL_STRING;
    }
    if (strcmp(tname, "boolean") == 0 || strcmp(tname, "bool") == 0) {
        return v.type == VSS_VAL_BOOL;
    }
    if (strcmp(tname, "empty") == 0 || strcmp(tname, "null") == 0 || strcmp(tname, "none") == 0) {
        return v.type == VSS_VAL_EMPTY;
    }
    if (strcmp(tname, "list") == 0) {
        return v.type == VSS_VAL_LIST;
    }
    if (strcmp(tname, "map") == 0) {
        return v.type == VSS_VAL_MAP;
    }
    if (strcmp(tname, "buffer") == 0) {
        return v.type == VSS_VAL_BUFFER;
    }
    if (strcmp(tname, "task") == 0 || strcmp(tname, "function") == 0) {
        return v.type == VSS_VAL_TASK || v.type == VSS_VAL_CLOSURE ||
               v.type == VSS_VAL_FUNCTION || v.type == VSS_VAL_NATIVE;
    }
    if (strcmp(tname, "object") == 0) {
        return v.type == VSS_VAL_INSTANCE;
    }
    if (strcmp(tname, "choices") == 0) {
        return v.type == VSS_VAL_ENUM_VAL || v.type == VSS_VAL_ENUM;
    }
    if (v.type == VSS_VAL_INSTANCE && v.as.instance && v.as.instance->klass) {
        VSS_ObjClass *k = v.as.instance->klass;
        while (k) {
            if (k->name && strcmp(k->name, tname) == 0) {
                return true;
            }
            k = k->parent;
        }
    }
    if (v.type == VSS_VAL_ENUM_VAL && v.as.enm_val && v.as.enm_val->enum_name) {
        return strcmp(v.as.enm_val->enum_name, tname) == 0;
    }
    return false;
}

bool vss_value_truthy(VSS_Value v) {
    switch (v.type) {
        case VSS_VAL_BOOL:
            return v.as.boolean;
        case VSS_VAL_EMPTY:
            return false;
        case VSS_VAL_NUMBER:
            return v.as.number != 0.0;
        case VSS_VAL_STRING:
            return strlen(v.as.string->chars) > 0;
        case VSS_VAL_LIST:
            return v.as.list->count > 0;
        case VSS_VAL_BUFFER:
            return v.as.buffer->size > 0;
        default:
            return true;
    }
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} VssToStrBuf;

static void vss_strbuf_append_len(VssToStrBuf *sb, const char *s, size_t n) {
    if (!s || n == 0) return;
    if (sb->len + n + 1 > sb->cap) {
        size_t new_cap = sb->cap == 0 ? 64 : sb->cap * 2;
        while (new_cap < sb->len + n + 1) new_cap *= 2;
        char *nb = (char *)realloc(sb->data, new_cap);
        if (!nb) return;
        sb->data = nb;
        sb->cap = new_cap;
    }
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void vss_strbuf_append(VssToStrBuf *sb, const char *s) {
    if (!s) return;
    vss_strbuf_append_len(sb, s, strlen(s));
}

static bool vss_ptr_visited(const void **visited, size_t depth, const void *ptr) {
    for (size_t i = 0; i < depth; i++) {
        if (visited[i] == ptr) return true;
    }
    return false;
}

static void vss_value_to_string_buf(VSS_Value v, VssToStrBuf *sb, const void **visited, size_t depth) {
    char buffer[256];
    switch (v.type) {
        case VSS_VAL_NUMBER:
            snprintf(buffer, sizeof(buffer), "%g", v.as.number);
            vss_strbuf_append(sb, buffer);
            return;
        case VSS_VAL_STRING:
            vss_strbuf_append(sb, v.as.string->chars ? v.as.string->chars : "");
            return;
        case VSS_VAL_BOOL:
            vss_strbuf_append(sb, v.as.boolean ? "yes" : "no");
            return;
        case VSS_VAL_EMPTY:
            vss_strbuf_append(sb, "empty");
            return;
        case VSS_VAL_LIST: {
            if (depth >= 64 || vss_ptr_visited(visited, depth, v.as.list)) {
                vss_strbuf_append(sb, "[...]");
                return;
            }
            visited[depth] = v.as.list;
            vss_strbuf_append_len(sb, "[", 1);
            for (size_t i = 0; i < v.as.list->count; i++) {
                vss_value_to_string_buf(v.as.list->items[i], sb, visited, depth + 1);
                if (i + 1 < v.as.list->count) {
                    vss_strbuf_append_len(sb, ", ", 2);
                }
            }
            vss_strbuf_append_len(sb, "]", 1);
            return;
        }
        case VSS_VAL_MAP: {
            if (depth >= 64 || vss_ptr_visited(visited, depth, v.as.map)) {
                vss_strbuf_append(sb, "map [ ... ]");
                return;
            }
            visited[depth] = v.as.map;
            vss_strbuf_append(sb, "map [ ");
            for (size_t i = 0; i < v.as.map->count; i++) {
                vss_strbuf_append_len(sb, "\"", 1);
                vss_strbuf_append(sb, v.as.map->entries[i].key);
                vss_strbuf_append_len(sb, "\": ", 3);
                vss_value_to_string_buf(v.as.map->entries[i].value, sb, visited, depth + 1);
                vss_strbuf_append_len(sb, " ", 1);
            }
            vss_strbuf_append_len(sb, "]", 1);
            return;
        }
        case VSS_VAL_TASK:
        case VSS_VAL_CLOSURE:
        case VSS_VAL_FUNCTION:
            vss_strbuf_append(sb, "<task>");
            return;
        case VSS_VAL_NATIVE:
            vss_strbuf_append(sb, "<native task>");
            return;
        case VSS_VAL_BOUND_NATIVE:
            snprintf(buffer, sizeof(buffer), "<bound method %s>",
                     (v.as.bound_native && v.as.bound_native->name) ? v.as.bound_native->name : "native");
            vss_strbuf_append(sb, buffer);
            return;
        case VSS_VAL_CLASS:
            snprintf(buffer, sizeof(buffer), "<class %s>", v.as.klass->name);
            vss_strbuf_append(sb, buffer);
            return;
        case VSS_VAL_INSTANCE:
            snprintf(buffer, sizeof(buffer), "<instance %s>", v.as.instance->klass->name);
            vss_strbuf_append(sb, buffer);
            return;
        case VSS_VAL_ENUM:
            snprintf(buffer, sizeof(buffer), "<enum %s>", v.as.enm->name);
            vss_strbuf_append(sb, buffer);
            return;
        case VSS_VAL_ENUM_VAL:
            snprintf(buffer, sizeof(buffer), "%s.%s", v.as.enm_val->enum_name, v.as.enm_val->member_name);
            vss_strbuf_append(sb, buffer);
            return;
        case VSS_VAL_BUFFER:
            if (v.as.buffer->is_secret) {
                vss_strbuf_append(sb, "<secret-buffer [REDACTED]>");
            } else {
                snprintf(buffer, sizeof(buffer), "<buffer %zu bytes>", v.as.buffer->size);
                vss_strbuf_append(sb, buffer);
            }
            return;
    }
    vss_strbuf_append(sb, "<unknown>");
}

char *vss_value_to_string(VSS_Value v) {
    const void *visited[64];
    VssToStrBuf sb = {NULL, 0, 0};
    sb.data = (char *)malloc(32);
    if (sb.data) {
        sb.data[0] = '\0';
        sb.cap = 32;
    }
    vss_value_to_string_buf(v, &sb, visited, 0);
    return sb.data ? sb.data : safe_strdup("");
}

void vss_val_list_append(VSS_ValList *list, VSS_Value item) {
    if (!list) return;
    if (list->count >= list->capacity) {
        list->capacity = list->capacity == 0 ? 8 : list->capacity * 2;
        list->items = realloc(list->items, sizeof(VSS_Value) * list->capacity);
    }
    list->items[list->count++] = item;
}

void vss_val_list_append(VSS_ValList *list, VSS_Value item) {
    if (!list) return;
    if (list->count >= list->capacity) {
        list->capacity = list->capacity == 0 ? 8 : list->capacity * 2;
        list->items = realloc(list->items, sizeof(VSS_Value) * list->capacity);
    }
    list->items[list->count++] = item;
}

void vss_value_say(VSS_Value v) {
    if (v.type == VSS_VAL_STRING) {
        // Spec 10: "say prints a readable text form of the value followed by a newline."
        // For string, this is its raw characters.
        if (vss_explorer_is_active()) {
            vss_explorer_append_output(v.as.string->chars, true);
        } else {
            printf("%s\n", v.as.string->chars);
        }
    } else {
        char *s = vss_value_to_string(v);
        if (vss_explorer_is_active()) {
            vss_explorer_append_output(s, true);
        } else {
            printf("%s\n", s);
        }
        free(s);
    }
}
