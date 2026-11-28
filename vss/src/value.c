#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "value.h"
#include "env.h"
#include "ast.h"
#include "object.h"
#include "explorer.h"

// Helper to duplicate string safely
static char *safe_strdup(const char *s) {
    if (!s) return NULL;
    char *dup = malloc(strlen(s) + 1);
    if (dup) {
        strcpy(dup, s);
    }
    return dup;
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
    v.as.map->entries = NULL;
    v.as.map->count = 0;
    v.as.map->capacity = 0;
    return v;
}

VSS_Value vss_value_new_buffer(size_t size) {
    VSS_Value v;
    v.type = VSS_VAL_BUFFER;
    v.as.buffer = malloc(sizeof(VSS_ValBuffer));
    v.as.buffer->ref_count = 1;
    v.as.buffer->size = size;
    v.as.buffer->capacity = size < 16 ? 16 : size;
    v.as.buffer->data = calloc(v.as.buffer->capacity, 1);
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
                for (size_t i = 0; i < v.as.list->count; i++) {
                    vss_value_release(v.as.list->items[i]);
                }
                free(v.as.list->items);
                free(v.as.list);
            }
            break;
        case VSS_VAL_MAP:
            v.as.map->ref_count--;
            if (v.as.map->ref_count == 0) {
                for (size_t i = 0; i < v.as.map->count; i++) {
                    free(v.as.map->entries[i].key);
                    vss_value_release(v.as.map->entries[i].value);
                }
                free(v.as.map->entries);
                free(v.as.map);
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
            }
            break;
        case VSS_VAL_INSTANCE:
            v.as.instance->ref_count--;
            if (v.as.instance->ref_count == 0) {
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
                if (v.as.buffer->data) free(v.as.buffer->data);
                free(v.as.buffer);
            }
            break;
        default:
            break;
    }
}

bool vss_value_same_as(VSS_Value a, VSS_Value b) {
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
                if (!vss_value_same_as(a.as.list->items[i], b.as.list->items[i])) return false;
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
                        if (!vss_value_same_as(a.as.map->entries[i].value, b.as.map->entries[j].value)) {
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
            if (a.as.buffer->size != b.as.buffer->size) return false;
            return memcmp(a.as.buffer->data, b.as.buffer->data, a.as.buffer->size) == 0;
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

char *vss_value_to_string(VSS_Value v) {
    char buffer[256];
    switch (v.type) {
        case VSS_VAL_NUMBER:
            // Format number cleanly
            snprintf(buffer, sizeof(buffer), "%g", v.as.number);
            return safe_strdup(buffer);
        case VSS_VAL_STRING:
            return safe_strdup(v.as.string->chars);
        case VSS_VAL_BOOL:
            return safe_strdup(v.as.boolean ? "yes" : "no");
        case VSS_VAL_EMPTY:
            return safe_strdup("empty");
        case VSS_VAL_LIST: {
            // Estimate size and build string
            size_t total_len = 3; // "[" + "]" + null
            for (size_t i = 0; i < v.as.list->count; i++) {
                char *s = vss_value_to_string(v.as.list->items[i]);
                total_len += strlen(s) + 2; // string + ", "
                free(s);
            }
            char *result = malloc(total_len);
            strcpy(result, "[");
            for (size_t i = 0; i < v.as.list->count; i++) {
                char *s = vss_value_to_string(v.as.list->items[i]);
                strcat(result, s);
                free(s);
                if (i < v.as.list->count - 1) {
                    strcat(result, ", ");
                }
            }
            strcat(result, "]");
            return result;
        }
        case VSS_VAL_MAP: {
            size_t total_len = 8; // "map [ " + "]" + null
            for (size_t i = 0; i < v.as.map->count; i++) {
                char *val_str = vss_value_to_string(v.as.map->entries[i].value);
                total_len += strlen(v.as.map->entries[i].key) + strlen(val_str) + 6; // '"' + key + '": ' + val_str + ' '
                free(val_str);
            }
            char *result = malloc(total_len);
            strcpy(result, "map [ ");
            for (size_t i = 0; i < v.as.map->count; i++) {
                strcat(result, "\"");
                strcat(result, v.as.map->entries[i].key);
                strcat(result, "\": ");
                char *val_str = vss_value_to_string(v.as.map->entries[i].value);
                strcat(result, val_str);
                free(val_str);
                strcat(result, " ");
            }
            strcat(result, "]");
            return result;
        }
        case VSS_VAL_TASK:
            return safe_strdup("<task>");
        case VSS_VAL_NATIVE:
            return safe_strdup("<native task>");
        case VSS_VAL_CLOSURE:
            return safe_strdup("<task>");
        case VSS_VAL_FUNCTION:
            return safe_strdup("<task>");
        case VSS_VAL_CLASS: {
            char buf[128];
            snprintf(buf, sizeof(buf), "<class %s>", v.as.klass->name);
            return safe_strdup(buf);
        }
        case VSS_VAL_INSTANCE: {
            char buf[128];
            snprintf(buf, sizeof(buf), "<instance %s>", v.as.instance->klass->name);
            return safe_strdup(buf);
        }
        case VSS_VAL_ENUM: {
            char buf[128];
            snprintf(buf, sizeof(buf), "<enum %s>", v.as.enm->name);
            return safe_strdup(buf);
        }
        case VSS_VAL_ENUM_VAL: {
            char buf[128];
            snprintf(buf, sizeof(buf), "%s.%s", v.as.enm_val->enum_name, v.as.enm_val->member_name);
            return safe_strdup(buf);
        }
        case VSS_VAL_BUFFER: {
            char buf[128];
            snprintf(buf, sizeof(buf), "<buffer %zu bytes>", v.as.buffer->size);
            return safe_strdup(buf);
        }
    }
    return safe_strdup("<unknown>");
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
