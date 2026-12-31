/* capnpc-c.c
 *
 * Copyright (C) 2013 James McKaskill
 *
 * This software may be modified and distributed under the terms
 * of the MIT license.  See the LICENSE file for details.
 */
#define _POSIX_C_SOURCE 200809L

#include "schema.capnp.h"
#include "str.h"
#include "codecgen.h"
#include "reflectgen.h"
#include <inttypes.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <ctype.h>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#endif

struct id_bst {
	uint64_t id;
	struct id_bst *left;
	struct id_bst *right;
};

struct string_list {
	const char *string;
	struct string_list *prev;
	struct string_list *next;
};

static struct str SRC = STR_INIT, HDR = STR_INIT;
static struct capn g_valcapn;
static struct capn_segment g_valseg;
static int g_valc;

/* Each constant is copied through the same root pointer. Zero that
 * word after the value is copied out, so the next constant is its own
 * object. An occupied root would wipe the constant just emitted. */
static void clear_val_root(void)
{
	capn_ptr root = capn_root(&g_valcapn);

	if (root.type == CAPN_PTR_LIST && root.data)
		memset(root.data, 0, 8);
}
static int g_val0used, g_nullused, g_textnullused;

/* capnp/stream.capnp */
#define CAPNP_STREAM_FILE_ID 0x86c366a91393f3f8ULL

#define ANNOTATION_RPCSTUBS	0xe5f6071829304a5bUL

static int g_fieldgetset = 0;
static int g_codecgen = 0;
static int g_reflect = 0;
static int g_rpcstubs = 0;
static capnp_ctx_t g_ctx;

static void bind_codec_ctx(void) {
	g_ctx.HDR = &HDR;
	g_ctx.SRC = &SRC;
	g_ctx.g_nullused = &g_nullused;
	g_ctx.g_val0used = &g_val0used;
	g_ctx.g_codecgen = &g_codecgen;
	g_ctx.g_fieldgetset = &g_fieldgetset;
}

static struct capn_tree *g_node_tree;

static struct node *find_node_mayfail(uint64_t id) {
	struct node *s = (struct node*) g_node_tree;
	while (s && s->n.id != id) {
		s = (struct node*) s->hdr.link[s->n.id < id];
	}
	return s;
}

struct node *find_node(uint64_t id)
{
	struct node *s = find_node_mayfail(id);
	if (s == NULL) {
		fprintf(stderr, "can't find node with id 0x%x%x\n", (uint32_t) (id >> 32), (uint32_t) id);
		exit(2);
	}
	return s;
}

static void insert_node(struct node *s) {
	struct capn_tree **x = &g_node_tree;
	while (*x) {
		s->hdr.parent = *x;
		x = &(*x)->link[((struct node*)*x)->n.id < s->n.id];
	}
	*x = &s->hdr;
	g_node_tree = capn_tree_insert(g_node_tree, &s->hdr);
}

static struct id_bst * insert_id(struct id_bst * bst, uint64_t id)
{
	struct id_bst ** current = &bst;

	while (*current)
	{
		if (id > (*current)->id)
		{
			current = &(*current)->right;
		}
		else if (id < (*current)->id)
		{
			current = &(*current)->left;
		}
		else
		{
			return bst;
		}
	}

	*current = malloc(sizeof **current);
	(*current)->id = id;
	(*current)->left = NULL;
	(*current)->right = NULL;

	return bst;
}

static bool contains_id(struct id_bst * bst, uint64_t id)
{
	struct id_bst * current = bst;

	while (current)
	{
		if (id == current->id)
		{
			return true;
		}
		else if (id < current->id)
		{
			current = current->left;
		}
		else
		{
			current = current->right;
		}
	}

	return false;
}

static void free_id_bst(struct id_bst * bst)
{
	if (bst)
	{
		free_id_bst(bst->left);
		free_id_bst(bst->right);
		free(bst);
	}
}

/* string_list implementation */

static struct string_list * insert_file(struct string_list * list, const char *string)
{
	struct string_list ** current = &list;
	struct string_list ** prev = NULL;

	while (*current)
	{
		prev = current;
		current = &(*current)->next;
	}

	*current = malloc(sizeof **current);
	(*current)->string = string;
	(*current)->prev = prev == NULL ? NULL : *prev;
	(*current)->next = NULL;

	return list;
}

static void free_string_list(struct string_list * list)
{
	if (list)
	{
		free_string_list(list->next);
		free(list);
	}
}


static int file_has_annotation(struct node *file, uint64_t id) {
	int i;
	for (i = 0; file && i < capn_len(file->n.annotations); i++) {
		struct Annotation a;
		get_Annotation(&a, file->n.annotations, i);
		if (a.id == id)
			return 1;
	}
	return 0;
}

/* Mark every method's parameter and result struct so rpc stubs are
 * generated for it. A parameter list is a detached struct (scopeId 0)
 * with no name of its own: give it <Interface>_<method>_params or
 * _results and list it with the file's nodes. A named struct already
 * belongs to the file (scopeId != 0, or resolve_names has named it)
 * and only needs the flag. */
static void name_method_structs(struct node *n, struct node *file) {
	int i, k, count = capn_len(n->n._interface.methods);
	for (i = 0; i < count; i++) {
		struct Method m;
		get_Method(&m, n->n._interface.methods, i);
		for (k = 0; k < 2; k++) {
			struct node *sn = find_node_mayfail(k ? m.resultStructType : m.paramStructType);
			if (sn == NULL || sn->n.which != Node__struct || sn->n._struct.isGroup)
				continue;
			/* `-> stream` names capnp/stream.capnp:StreamResult. That
			 * file has no generated header, and the handler takes no
			 * results struct. */
			if (sn->n.scopeId == CAPNP_STREAM_FILE_ID)
				continue;
			sn->rpc_struct = 1;
			if (sn->name.len != 0 || sn->n.scopeId != 0)
				continue;
			str_addf(&sn->name, "%s_%.*s_%s", n->name.str, m.name.len, m.name.str,
					k ? "results" : "params");
			sn->next_file_node = file->file_nodes;
			file->file_nodes = sn;
		}
	}
}

/* resolve_names recursively follows the nestedNodes tree in order to
 * set node->name.
 * It also builds up the list of nodes within a file (file_nodes and
 * next_file_node). */
static void resolve_names(struct str *b, struct node *n, capn_text name, struct node *file, const char *namespace) {
	int i, sz = b->len;
	str_add(b, namespace, -1);
	str_add(b, name.str, name.len);
	str_add(&n->name, b->str, b->len);
	str_add(b, "_", 1);

	for (i = capn_len(n->n.nestedNodes)-1; i >= 0; i--) {
		struct Node_NestedNode nest;
		get_Node_NestedNode(&nest, n->n.nestedNodes, i);
		struct node *nn = find_node_mayfail(nest.id);
		if (nn != NULL) {
			resolve_names(b, nn, nest.name, file, namespace);
		}
	}

	if (n->n.which == Node__struct) {
		for (i = capn_len(n->n._struct.fields)-1; i >= 0; i--) {
			if (n->fields[i].group) {
				resolve_names(b, n->fields[i].group, n->fields[i].f.name, file, namespace);
			}
		}
	}

	if (n->n.which != Node__struct || !n->n._struct.isGroup) {
		n->next_file_node = file->file_nodes;
		file->file_nodes = n;
	}

	if (n->n.which == Node__interface && file_has_annotation(file, ANNOTATION_RPCSTUBS))
		name_method_structs(n, file);

	str_setlen(b, sz);
}

static void define_enum(struct node *n) {
	int i;

	str_addf(&HDR, "\nenum %s {", n->name.str);
	for (i = 0; i < capn_len(n->n._enum.enumerants); i++) {
		struct Enumerant e;
		get_Enumerant(&e, n->n._enum.enumerants, i);
		if (i) {
			str_addf(&HDR, ",");
		}
		str_addf(&HDR, "\n\t%s_%s = %d", n->name.str, e.name.str, i);
	}
	str_addf(&HDR, "\n};\n");

	for (i = capn_len(n->n.annotations)-1; i >= 0; i--) {
		struct Annotation a;
		struct Value v;
		get_Annotation(&a, n->n.annotations, i);
		read_Value(&v, a.value);

		switch (a.id) {
		case 0xcefaf27713042144UL:
			if (v.which != Value_text) {
				fprintf(stderr, "schema breakage on $C::typedefto annotation\n");
				exit(2);
			}

			str_addf(&HDR, "\ntypedef enum %s %s;\n", n->name.str, v.text.str);
			break;
		}
	}
}

/* Bindings in scope while a branded struct is being emitted. */
struct brand_subst {
	uint64_t scope;
	uint16_t index;
	Type_ptr type;
};

#define BRAND_SUBST_MAX 32
static struct brand_subst g_subst[BRAND_SUBST_MAX];
static int g_nsubst;

struct brand_done {
	char *name;
	struct brand_done *next;
};
static struct brand_done *g_brand_done;

/* Several generated files can name the same brand, and one program can
 * include all of their headers and link all of their sources. The first
 * header a translation unit sees defines the brand and maps each function
 * name to the copy in its own source file. */
static uint64_t g_brand_file_id;
static struct str *g_brand_hdr, *g_brand_src;

static void brand_name_macros(struct str *out, const struct str *src) {
	const char *p = src->str, *end = src->str + src->len;

	while (p < end) {
		const char *eol = memchr(p, '\n', (size_t) (end - p));
		const char *paren, *id;
		if (eol == NULL)
			eol = end;
		if ((isalpha((unsigned char) *p) || *p == '_') &&
		    strncmp(p, "static", 6) != 0 &&
		    (paren = memchr(p, '(', (size_t) (eol - p))) != NULL) {
			id = paren;
			while (id > p && (isalnum((unsigned char) id[-1]) || id[-1] == '_'))
				id--;
			if (id < paren)
				str_addf(out, "#define %.*s %.*s_%" PRIx64 "\n",
				         (int) (paren - id), id,
				         (int) (paren - id), id, g_brand_file_id);
		}
		p = eol + 1;
	}
}

static void brand_done_clear(void) {
	while (g_brand_done) {
		struct brand_done *n = g_brand_done->next;
		free(g_brand_done->name);
		free(g_brand_done);
		g_brand_done = n;
	}
	g_nsubst = 0;
}

static int brand_emitted(const char *name) {
	struct brand_done *d;
	for (d = g_brand_done; d != NULL; d = d->next) {
		if (!strcmp(d->name, name))
			return 1;
	}
	return 0;
}

static void brand_mark(const char *name) {
	struct brand_done *d = calloc(1, sizeof *d);
	if (d == NULL) {
		fprintf(stderr, "out of memory marking a brand\n");
		exit(2);
	}
	d->name = strdup(name);
	if (d->name == NULL) {
		free(d);
		fprintf(stderr, "out of memory marking a brand\n");
		exit(2);
	}
	d->next = g_brand_done;
	g_brand_done = d;
}

static int scope_param_count(uint64_t scope_id)
{
	struct node *n = find_node_mayfail(scope_id);
	if (n == NULL)
		return 0;
	return capn_len(n->n.parameters);
}

/* A binding already pushed by the brand outside this one. */
static int subst_at(uint64_t scope, uint16_t index, int limit, Type_ptr *out)
{
	int i;
	for (i = limit - 1; i >= 0; i--) {
		if (g_subst[i].scope == scope && g_subst[i].index == index) {
			*out = g_subst[i].type;
			return 1;
		}
	}
	return 0;
}

static int push_brand(Brand_ptr brand) {
	struct Brand b;
	int i, j, saved = g_nsubst;
	memset(&b, 0, sizeof b);
	read_Brand(&b, brand);
	for (i = 0; i < capn_len(b.scopes); i++) {
		struct Brand_Scope sc;
		int p, pc;
		memset(&sc, 0, sizeof sc);
		get_Brand_Scope(&sc, b.scopes, i);
		/* inherit is the pass-through: each parameter of this scope
		 * is bound to whatever the enclosing brand already bound it
		 * to. schema.capnp Brand.Scope.inherit. */
		if (sc.which == Brand_Scope_inherit) {
			pc = scope_param_count(sc.scopeId);
			for (p = 0; p < pc; p++) {
				Type_ptr tp;
				if (!subst_at(sc.scopeId, (uint16_t) p, saved, &tp))
					continue;
				if (g_nsubst >= BRAND_SUBST_MAX) {
					fprintf(stderr, "too many brand bindings\n");
					exit(2);
				}
				g_subst[g_nsubst].scope = sc.scopeId;
				g_subst[g_nsubst].index = (uint16_t) p;
				g_subst[g_nsubst].type = tp;
				g_nsubst++;
			}
			continue;
		}
		if (sc.which != Brand_Scope_bind)
			continue;
		for (j = 0; j < capn_len(sc.bind); j++) {
			struct Brand_Binding bd;
			memset(&bd, 0, sizeof bd);
			get_Brand_Binding(&bd, sc.bind, j);
			if (bd.which != Brand_Binding_type)
				continue;
			if (g_nsubst >= BRAND_SUBST_MAX) {
				fprintf(stderr, "too many brand bindings\n");
				exit(2);
			}
			g_subst[g_nsubst].scope = sc.scopeId;
			g_subst[g_nsubst].index = (uint16_t) j;
			g_subst[g_nsubst].type = bd.type;
			g_nsubst++;
		}
	}
	return saved;
}

static void append_type_token(struct str *o, Type_ptr tp, int depth);

/* Append _Binding tokens. Returns 1 when at least one binding is a type. */
static int append_brand_binds(struct str *o, Brand_ptr brand) {
	struct Brand b;
	int i, j, any = 0;
	if (brand.p.type == CAPN_NULL)
		return 0;
	memset(&b, 0, sizeof b);
	read_Brand(&b, brand);
	for (i = 0; i < capn_len(b.scopes); i++) {
		struct Brand_Scope sc;
		memset(&sc, 0, sizeof sc);
		get_Brand_Scope(&sc, b.scopes, i);
		if (sc.which == Brand_Scope_inherit) {
			int p, pc = scope_param_count(sc.scopeId);
			int concrete = 0;
			for (p = 0; p < pc; p++) {
				Type_ptr tp;
				if (subst_at(sc.scopeId, (uint16_t) p, g_nsubst, &tp))
					concrete = 1;
			}
			/* No enclosing binding: the parameters stay themselves,
			 * which is the unbound generic, not a new name. */
			if (!concrete)
				continue;
			for (p = 0; p < pc; p++) {
				Type_ptr tp;
				str_add(o, "_", 1);
				if (subst_at(sc.scopeId, (uint16_t) p, g_nsubst, &tp))
					append_type_token(o, tp, 0);
				else
					str_add(o, "AnyPointer", -1);
				any = 1;
			}
			continue;
		}
		if (sc.which != Brand_Scope_bind)
			continue;
		for (j = 0; j < capn_len(sc.bind); j++) {
			struct Brand_Binding bd;
			memset(&bd, 0, sizeof bd);
			get_Brand_Binding(&bd, sc.bind, j);
			str_add(o, "_", 1);
			if (bd.which == Brand_Binding_type) {
				append_type_token(o, bd.type, 0);
				any = 1;
			} else {
				str_add(o, "AnyPointer", -1);
			}
		}
	}
	return any;
}

static void append_type_token(struct str *o, Type_ptr tp, int depth) {
	struct Type t;
	static const char *prim[] = {
		"Void", "Bool", "Int8", "Int16", "Int32", "Int64",
		"UInt8", "UInt16", "UInt32", "UInt64", "Float32", "Float64",
		"Text", "Data"
	};
	int i;
	if (depth > 8) {
		str_add(o, "Type", -1);
		return;
	}
	memset(&t, 0, sizeof t);
	read_Type(&t, tp);
	if (t.which == Type_anyPointer &&
	    t.anyPointer.which == Type_anyPointer_parameter) {
		for (i = g_nsubst - 1; i >= 0; i--) {
			if (g_subst[i].scope == t.anyPointer.parameter.scopeId &&
			    g_subst[i].index == t.anyPointer.parameter.parameterIndex) {
				append_type_token(o, g_subst[i].type, depth + 1);
				return;
			}
		}
		str_add(o, "Param", -1);
		return;
	}
	if (t.which >= Type__void && t.which <= Type_data) {
		str_add(o, prim[t.which], -1);
		return;
	}
	switch (t.which) {
	case Type__list:
		str_add(o, "List_", -1);
		append_type_token(o, t._list.elementType, depth + 1);
		break;
	case Type__enum:
		str_add(o, find_node(t._enum.typeId)->name.str, -1);
		break;
	case Type__struct:
	case Type__interface: {
		struct node *sn = find_node(t.which == Type__struct ? t._struct.typeId : t._interface.typeId);
		Brand_ptr br = t.which == Type__struct ? t._struct.brand : t._interface.brand;
		str_add(o, (sn->name.str && sn->name.len) ? sn->name.str : "Anon", -1);
		append_brand_binds(o, br);
		break;
	}
	case Type_anyPointer:
		if (t.anyPointer.which == Type_anyPointer_unconstrained &&
		    t.anyPointer.unconstrained.which == Type_anyPointer_unconstrained__struct)
			str_add(o, "AnyStruct", -1);
		else if (t.anyPointer.which == Type_anyPointer_unconstrained &&
		         t.anyPointer.unconstrained.which == Type_anyPointer_unconstrained__list)
			str_add(o, "AnyList", -1);
		else if (t.anyPointer.which == Type_anyPointer_unconstrained &&
		         t.anyPointer.unconstrained.which == Type_anyPointer_unconstrained_capability)
			str_add(o, "Capability", -1);
		else
			str_add(o, "AnyPointer", -1);
		break;
	default:
		str_add(o, "Type", -1);
		break;
	}
}

static int c_name_taken(struct capn_tree *t, const char *name) {
	while (t != NULL) {
		struct node *n = (struct node *) t;
		if (n->name.str != NULL && strcmp(n->name.str, name) == 0 &&
		    (n->n.which == Node__struct || n->n.which == Node__enum ||
		     n->n.which == Node__interface))
			return 1;
		if (c_name_taken(t->link[0], name))
			return 1;
		t = t->link[1];
	}
	return 0;
}

const char *node_brand_name(struct node *n, Brand_ptr brand) {
	static struct str buf = STR_INIT;
	int base;
	if (n == NULL || n->name.str == NULL || n->name.len == 0)
		return "";
	str_reset(&buf);
	str_add(&buf, n->name.str, -1);
	base = buf.len;
	if (!append_brand_binds(&buf, brand) || buf.len == base)
		return n->name.str;
	/* A schema struct, such as one under $C.namespace("Box_"), can
	 * already own the readable name of Box(Text). */
	if (c_name_taken(g_node_tree, buf.str))
		str_addf(&buf, "_b%" PRIx64, n->n.id);
	return buf.str;
}

static void emit_branded(struct node *n, Brand_ptr brand, const char *name);

static Type_ptr subst_type(Type_ptr tp) {
	int depth;
	for (depth = 0; depth < 8; depth++) {
		struct Type t;
		int i;
		memset(&t, 0, sizeof t);
		read_Type(&t, tp);
		if (t.which != Type_anyPointer ||
		    t.anyPointer.which != Type_anyPointer_parameter)
			return tp;
		for (i = g_nsubst - 1; i >= 0; i--) {
			if (g_subst[i].scope == t.anyPointer.parameter.scopeId &&
			    g_subst[i].index == t.anyPointer.parameter.parameterIndex)
				break;
		}
		if (i < 0)
			return tp;
		tp = g_subst[i].type;
	}
	return tp;
}

/* Use a branded name when the type carries bindings, and emit that
 * instantiation before the field that names it. The returned pointer
 * is sn->name.str or v->tname_buf. */
static const char *branded_struct_name(struct value *v, struct node *sn, Brand_ptr brand) {
	const char *nm = node_brand_name(sn, brand);
	struct str owned = STR_INIT;
	if (sn->name.str == NULL || nm == sn->name.str)
		return sn->name.str ? sn->name.str : "";
	str_add(&owned, nm, -1);
	emit_branded(sn, brand, owned.str);
	strf(&v->tname_buf, "%s", owned.str);
	str_release(&owned);
	return v->tname_buf.str;
}

static const char *with_suffix(struct value *v, const char *base, const char *suffix) {
	struct str tmp = STR_INIT;
	str_add(&tmp, base, -1);
	v->tname = strf(&v->tname_buf, "%s%s", tmp.str, suffix);
	str_release(&tmp);
	return v->tname;
}

static void decode_value(struct value* v, Type_ptr type, Value_ptr value, const char *symbol) {
	struct Type list_type;
	memset(v, 0, sizeof(*v));
	read_Type(&v->t, subst_type(type));
	if (v->t.which == Type__list)
		v->t._list.elementType = subst_type(v->t._list.elementType);
	read_Value(&v->v, value);

	switch (v->t.which) {
	case Type__void:
		v->tname = "void";
		break;
	case Type__bool:
		v->tname = "unsigned";
		break;
	case Type_int8:
		v->tname = "int8_t";
		break;
	case Type_int16:
		v->tname = "int16_t";
		break;
	case Type_int32:
		v->tname = "int32_t";
		break;
	case Type_int64:
		v->tname = "int64_t";
		break;
	case Type_uint8:
		v->tname = "uint8_t";
		break;
	case Type_uint16:
		v->tname = "uint16_t";
		break;
	case Type_uint32:
		v->tname = "uint32_t";
		break;
	case Type_uint64:
		v->tname = "uint64_t";
		break;
	case Type_float32:
		v->tname = "float";
		break;
	case Type_float64:
		v->tname = "double";
		break;
	case Type_text:
		v->tname = "capn_text";
		break;
	case Type_data:
		v->tname = "capn_data";
		break;
	case Type__enum:
		v->tname = strf(&v->tname_buf, "enum %s", find_node(v->t._enum.typeId)->name.str);
		break;
	case Type__struct: {
		struct node *sn = find_node(v->t._struct.typeId);
		with_suffix(v, branded_struct_name(v, sn, v->t._struct.brand), "_ptr");
		break;
	}
	case Type__interface: {
		struct node *sn = find_node(v->t._interface.typeId);
		with_suffix(v, branded_struct_name(v, sn, v->t._interface.brand), "_ptr");
		break;
	}
	case Type_anyPointer:
		v->tname = "capn_ptr";
		break;
	case Type__list:
		read_Type(&list_type, v->t._list.elementType);

		switch (list_type.which) {
		case Type__void:
			v->tname = "capn_ptr";
			break;
		case Type__bool:
			v->tname = "capn_list1";
			break;
		case Type_int8:
		case Type_uint8:
			v->tname = "capn_list8";
			break;
		case Type_int16:
		case Type_uint16:
		case Type__enum:
			v->tname = "capn_list16";
			break;
		case Type_int32:
		case Type_uint32:
		case Type_float32:
			v->tname = "capn_list32";
			break;
		case Type_int64:
		case Type_uint64:
		case Type_float64:
			v->tname = "capn_list64";
			break;
		case Type_text:
		case Type_data:
		case Type_anyPointer:
		case Type__list:
			v->tname = "capn_ptr_list";
			break;
		case Type__struct: {
			struct node *sn = find_node(list_type._struct.typeId);
			with_suffix(v, branded_struct_name(v, sn, list_type._struct.brand), "_list");
			break;
		}
		case Type__interface: {
			struct node *sn = find_node(list_type._interface.typeId);
			with_suffix(v, branded_struct_name(v, sn, list_type._interface.brand), "_list");
			break;
		}
		}
	}

	switch (v->v.which) {
	case Value__bool:
		v->intval = v->v._bool;
		break;
	case Value_int8:
	case Value_uint8:
		v->intval = v->v.int8;
		break;
	case Value_int16:
	case Value_uint16:
		v->intval = v->v.int16;
		break;
	case Value__enum:
		v->intval = v->v._enum;
		break;
	case Value_int32:
	case Value_uint32:
	case Value_float32:
		v->intval = v->v.int32;
		break;
	case Value_int64:
	case Value_float64:
	case Value_uint64:
		v->intval = v->v.int64;
		break;
	case Value_text:
		if (v->v.text.len) {
			capn_ptr p = capn_root(&g_valcapn);
			if (capn_set_text(p, 0, v->v.text)) {
				fprintf(stderr, "failed to copy text\n");
				exit(2);
			}
			p = capn_getp(p, 0, 1);
			clear_val_root();
			if (!p.type)
				break;

			v->ptrval = p;

			bool symbol_provided = symbol;
			if (!symbol) {
				static struct str buf = STR_INIT;
				v->intval = ++g_valc;
				symbol = strf(&buf, "capn_val%d", (int) v->intval);
			}

			str_addf(&SRC, "%scapn_text %s = {%d,(char*)&capn_buf[%d],(struct capn_segment*)&capn_seg};\n",
					symbol_provided ? "" : "static ",
					symbol,
					p.len-1,
					(int) (p.data-p.seg->data-8));
		}
		break;

	case Value_data:
	case Value__struct:
	case Value_anyPointer:
	case Value__list:
		if (v->v.anyPointer.type) {
			capn_ptr p = capn_root(&g_valcapn);
			if (capn_setp(p, 0, v->v.anyPointer)) {
				fprintf(stderr, "failed to copy object\n");
				exit(2);
			}
			p = capn_getp(p, 0, 1);
			clear_val_root();
			if (!p.type)
				break;

			v->ptrval = p;

			bool symbol_provided = symbol;
			if (!symbol) {
				static struct str buf = STR_INIT;
				v->intval = ++g_valc;
				symbol = strf(&buf, "capn_val%d", (int) v->intval);
			}

			/* Empty Data/List defaults have a typed pointer with no
			 * payload. capn_buf is only emitted when g_valseg.len > 8,
			 * so a zero-length list must not reference it.
			 */
			int off = (p.seg && p.data) ? (int) (p.data - p.seg->data - 8) : -1;
			int empty_list = (p.type == CAPN_LIST || p.type == CAPN_PTR_LIST
					|| p.type == CAPN_BIT_LIST) && p.len == 0;
			int use_buf = !empty_list && off >= 0;

			str_addf(&SRC, "%s%s %s = {", symbol_provided ? "" : "static ", v->tname, symbol);
			if (strcmp(v->tname, "capn_ptr"))
				str_addf(&SRC, "{");

			if (use_buf) {
				str_addf(&SRC, "%d,%d,%d,%d,%d,%d,%d,(char*)&capn_buf[%d],(struct capn_segment*)&capn_seg,0,0,0",
						p.type,
						p.has_ptr_tag,
						p.is_list_member,
						p.is_composite_list,
						p.datasz,
						p.ptrs,
						p.len,
						off);
			} else {
				str_addf(&SRC, "CAPN_NULL,0,0,0,0,0,0,0,0,0,0,0");
			}

			if (strcmp(v->tname, "capn_ptr"))
				str_addf(&SRC, "}");

			str_addf(&SRC, "};\n");
		}
		break;

	case Value__interface:
	case Value__void:
		break;
	}
}

static char *to_screaming_snake(const char *name) {
	size_t n = strlen(name);
	char *out = malloc(n * 2 + 1);
	char *s;
	const unsigned char *p;

	if (!out) {
		fprintf(stderr, "out of memory converting constant name\n");
		exit(2);
	}

	s = out;
	for (p = (const unsigned char *) name; *p; p++) {
		*s++ = (char) toupper(*p);
		if (p[1] && islower(*p) && isupper(p[1]))
			*s++ = '_';
	}
	*s = '\0';
	return out;
}

static void define_const(struct node *n) {
	struct value v;
	char *name_snake = to_screaming_snake(n->name.str);

	decode_value(&v, n->n._const.type, n->n._const.value, n->name.str);

	switch (v.v.which) {
	case Value__bool:
	case Value_int8:
	case Value_int16:
	case Value_int32:
		str_addf(&HDR, "#define %s (%d)\n", name_snake, (int) v.intval);
		str_addf(&HDR, "extern const %s %s;\n", v.tname, n->name.str);
		str_addf(&SRC, "const %s %s = %s;\n", v.tname, n->name.str, name_snake);
		break;

	case Value_uint8:
		str_addf(&HDR, "#define %s (%u)\n", name_snake, (uint8_t) v.intval);
		str_addf(&HDR, "extern const %s %s;\n", v.tname, n->name.str);
		str_addf(&SRC, "const %s %s = %s;\n", v.tname, n->name.str, name_snake);
		break;

	case Value_uint16:
		str_addf(&HDR, "#define %s (%u)\n", name_snake, (uint16_t) v.intval);
		str_addf(&HDR, "extern const %s %s;\n", v.tname, n->name.str);
		str_addf(&SRC, "const %s %s = %s;\n", v.tname, n->name.str, name_snake);
		break;

	case Value_uint32:
		str_addf(&HDR, "#define %s (%uu)\n", name_snake, (uint32_t) v.intval);
		str_addf(&HDR, "extern const %s %s;\n", v.tname, n->name.str);
		str_addf(&SRC, "const %s %s = %s;\n", v.tname, n->name.str, name_snake);
		break;

	case Value__enum:
		str_addf(&HDR, "#define %s (%uu)\n", name_snake, (uint32_t) v.intval);
		str_addf(&HDR, "extern const %s %s;\n", v.tname, n->name.str);
		str_addf(&SRC, "const %s %s = (%s) %s;\n", v.tname, n->name.str, v.tname, name_snake);
		break;

	case Value_int64:
	case Value_uint64:
		str_addf(&HDR, "#define %s (((uint64_t) %#xu << 32) | %#xu)\n", name_snake,
				(uint32_t) (v.intval >> 32), (uint32_t) v.intval);
		str_addf(&HDR, "extern const %s %s;\n", v.tname, n->name.str);
		str_addf(&SRC, "const %s %s = %s;\n", v.tname, n->name.str, name_snake);
		break;

	case Value_float32:
		str_addf(&HDR, "extern const union capn_conv_f32 %s;\n", n->name.str);
		str_addf(&SRC, "const union capn_conv_f32 %s = {%#xu};\n", n->name.str, (uint32_t) v.intval);
		break;

	case Value_float64:
		str_addf(&HDR, "extern const union capn_conv_f64 %s;\n", n->name.str);
		str_addf(&SRC, "const union capn_conv_f64 %s = {((uint64_t) %#xu << 32) | %#xu};\n",
				n->name.str, (uint32_t) (v.intval >> 32), (uint32_t) v.intval);
		break;

	case Value_text:
	case Value_data:
	case Value__struct:
	case Value_anyPointer:
	case Value__list:
		str_addf(&HDR, "extern %s %s;\n", v.tname, n->name.str);
		if (!v.ptrval.type) {
			str_addf(&SRC, "%s %s;\n", v.tname, n->name.str);
		}
		break;

	case Value__interface:
	case Value__void:
		break;
	}

	str_release(&v.tname_buf);
	free(name_snake);
}

static void decode_field(struct field *fields, Field_list l, int i) {
	struct field f;
	memset(&f, 0, sizeof(f));
	get_Field(&f.f, l, i);

	if (f.f.codeOrder >= capn_len(l)) {
		fprintf(stderr, "unexpectedly large code order %d >= %d\n", f.f.codeOrder, capn_len(l));
		exit(3);
	}

	if (f.f.which == Field_group) {
		f.group = find_node(f.f.group.typeId);
	}

	memcpy(&fields[f.f.codeOrder], &f, sizeof(f));
}

static void schema_fail(const struct Node *n, const char *what) {
	fprintf(stderr, "%s: %s\n", n->displayName.str ? n->displayName.str : "?", what);
	exit(2);
}

/* The checks the Cap'n Proto C++ 1.6.1 SchemaLoader makes on a struct
 * node: slot and discriminant offsets in 64 bits, and each group field
 * naming a group whose scope is this struct. */
static void validate_struct(struct node *n) {
	struct Node *nd = &n->n;
	uint64_t data_bits = (uint64_t) nd->_struct.dataWordCount * 64u;
	uint64_t ptrs = nd->_struct.pointerCount;
	int nfields = capn_len(nd->_struct.fields);
	unsigned ndisc = nd->_struct.discriminantCount, nplain = 0;
	unsigned char *seen = NULL;
	int j;

	if (ndisc > 0) {
		if (ndisc == 1)
			schema_fail(nd, "union must have at least two members");
		if (ndisc > (unsigned) nfields)
			schema_fail(nd, "struct can't have more union fields than total fields");
		if (((uint64_t) nd->_struct.discriminantOffset + 1u) * 16u > data_bits)
			schema_fail(nd, "union discriminant is out-of-bounds");
		seen = calloc(ndisc, 1);
		if (!seen)
			schema_fail(nd, "out of memory");
	}
	for (j = 0; j < nfields; j++) {
		struct Field f;
		get_Field(&f, nd->_struct.fields, j);
		if (f.discriminantValue != 0xFFFF) {
			if (f.discriminantValue >= ndisc || seen[f.discriminantValue])
				schema_fail(nd, "invalid discriminantValue");
			seen[f.discriminantValue] = 1;
		} else if (++nplain > (unsigned) nfields - ndisc) {
			schema_fail(nd, "discriminantCount did not match fields");
		}
		if (f.which == Field_slot) {
			struct Type t;
			uint64_t bits = 0, is_ptr = 0, off = f.slot.offset;
			read_Type(&t, f.slot.type);
			switch (t.which) {
			case Type__void: break;
			case Type__bool: bits = 1; break;
			case Type_int8: case Type_uint8: bits = 8; break;
			case Type_int16: case Type_uint16: case Type__enum: bits = 16; break;
			case Type_int32: case Type_uint32: case Type_float32: bits = 32; break;
			case Type_int64: case Type_uint64: case Type_float64: bits = 64; break;
			default: is_ptr = 1; break;
			}
			if (bits * (off + 1u) > data_bits || is_ptr * (off + 1u) > ptrs)
				schema_fail(nd, "field offset out-of-bounds");
		} else if (f.which == Field_group) {
			const struct node *g = find_node(f.group.typeId);
			if (g == n || g->n.which != Node__struct || !g->n._struct.isGroup ||
			    g->n.scopeId != nd->id)
				schema_fail(nd, "group field's type is not a group scoped to this struct");
		}
	}
	if (nd->_struct.isGroup) {
		const struct node *sc = nd->scopeId ? find_node_mayfail(nd->scopeId) : NULL;
		if (!sc || sc->n.which != Node__struct)
			schema_fail(nd, "group node's scope must be a struct");
	}
	free(seen);
}

/* A group shares its scope's storage, so each scope grows to hold its
 * groups, up to the top-level struct. Sizes only grow and are bounded,
 * so the loop ends even on a scope cycle. */
static void grow_group_scopes(struct node *structs) {
	struct node *n;
	int grew;

	do {
		grew = 0;
		for (n = structs; n != NULL; n = n->next) {
			struct node *sc;

			if (!n->n._struct.isGroup)
				continue;
			sc = find_node(n->n.scopeId);
			if (sc->n._struct.dataWordCount < n->n._struct.dataWordCount) {
				sc->n._struct.dataWordCount = n->n._struct.dataWordCount;
				grew = 1;
			}
			if (sc->n._struct.pointerCount < n->n._struct.pointerCount) {
				sc->n._struct.pointerCount = n->n._struct.pointerCount;
				grew = 1;
			}
		}
	} while (grew);
}

static const char *xor_member(struct field *f) {
	static struct str buf = STR_INIT;

	if (f->v.intval) {
		switch (f->v.v.which) {
		case Value_int8:
		case Value_int16:
		case Value_int32:
			return strf(&buf, " ^ %d", (int32_t) f->v.intval);

		case Value_uint8:
			return strf(&buf, " ^ %uu", (uint8_t) f->v.intval);

		case Value_uint16:
		case Value__enum:
			return strf(&buf, " ^ %uu", (uint16_t) f->v.intval);

		case Value_uint32:
			return strf(&buf, " ^ %uu", (uint32_t) f->v.intval);

		case Value_float32:
			return strf(&buf, " ^ %#xu", (uint32_t) f->v.intval);

		case Value_int64:
			return strf(&buf, " ^ ((int64_t)((uint64_t) %#xu << 32) ^ %#xu)",
						(uint32_t) (f->v.intval >> 32), (uint32_t) f->v.intval);
		case Value_uint64:
		case Value_float64:
			return strf(&buf, " ^ ((uint64_t) %#xu << 32) ^ %#xu",
					(uint32_t) (f->v.intval >> 32), (uint32_t) f->v.intval);

		default:
			return "";
		}
	} else {
		return "";
	}
}

static const char *ptr_member(struct field *f, const char *var) {
	static struct str buf = STR_INIT;
	if (!strcmp(f->v.tname, "capn_ptr")) {
		return var;
	} else if (var[0] == '*') {
		return strf(&buf, "%s->p", var+1);
	} else {
		return strf(&buf, "%s.p", var);
	}
}

static void set_member(struct str *func, struct field *f, const char *ptr, const char *tab, const char *var) {
	const char *xor = xor_member(f);
	const char *pvar = ptr_member(f, var);

	if (f->v.t.which == Type__void)
		return;

	str_add(func, tab, -1);

	switch (f->v.t.which) {
	case Type__bool:
		str_addf(func, "capn_write1(%s, %d, %s != %d);\n", ptr, f->f.slot.offset, var, (int) f->v.intval);
		break;
	case Type_int8:
		str_addf(func, "capn_write8(%s, %d, (uint8_t) (%s%s));\n", ptr, f->f.slot.offset, var, xor);
		break;
	case Type_int16:
	case Type__enum:
		str_addf(func, "capn_write16(%s, %d, (uint16_t) (%s%s));\n", ptr, 2*f->f.slot.offset, var, xor);
		break;
	case Type_int32:
		str_addf(func, "capn_write32(%s, %d, (uint32_t) (%s%s));\n", ptr, 4*f->f.slot.offset, var, xor);
		break;
	case Type_int64:
		str_addf(func, "capn_write64(%s, %d, (uint64_t) (%s%s));\n", ptr, 8*f->f.slot.offset, var, xor);
		break;
	case Type_uint8:
		str_addf(func, "capn_write8(%s, %d, %s%s);\n", ptr, f->f.slot.offset, var, xor);
		break;
	case Type_uint16:
		str_addf(func, "capn_write16(%s, %d, %s%s);\n", ptr, 2*f->f.slot.offset, var, xor);
		break;
	case Type_uint32:
		str_addf(func, "capn_write32(%s, %d, %s%s);\n", ptr, 4*f->f.slot.offset, var, xor);
		break;
	case Type_float32:
		str_addf(func, "capn_write32(%s, %d, capn_from_f32(%s)%s);\n", ptr, 4*f->f.slot.offset, var, xor);
		break;
	case Type_uint64:
		str_addf(func, "capn_write64(%s, %d, %s%s);\n", ptr, 8*f->f.slot.offset, var, xor);
		break;
	case Type_float64:
		str_addf(func, "capn_write64(%s, %d, capn_from_f64(%s)%s);\n", ptr, 8*f->f.slot.offset, var, xor);
		break;
	case Type_text:
		g_textnullused = 1;
		if (f->v.ptrval.type) {
			str_addf(func, "capn_set_text(%s, %d, (%s.str != capn_val%d.str) ? %s : capn_text_null);\n",
					ptr, f->f.slot.offset, var, (int)f->v.intval, var);
		} else {
			g_val0used = 1;
			str_addf(func, "capn_set_text(%s, %d, (%s.str != capn_val0.str) ? %s : capn_text_null);\n",
					ptr, f->f.slot.offset, var, var);
		}
		break;
	case Type_data:
		if (!f->v.intval) {
			str_addf(func, "capn_set_data(%s, %d, %s);\n",
					ptr, f->f.slot.offset, var);
		} else {
			g_nullused = 1;
			str_addf(func, "capn_setp(%s, %d, (%s.data != capn_val%d.p.data) ? %s : capn_null);\n",
					ptr, f->f.slot.offset, pvar, (int)f->v.intval, pvar);
		}
		break;
	case Type__struct:
	case Type__interface:
	case Type__list:
	case Type_anyPointer:
		if (!f->v.intval) {
			g_nullused = 1;
			str_addf(func, "capn_setp(%s, %d, (%s.type != CAPN_NULL) ? %s : capn_null);\n",
					ptr, f->f.slot.offset, pvar, pvar);
		} else if (!strcmp(f->v.tname, "capn_ptr")) {
			g_nullused = 1;
			str_addf(func, "capn_setp(%s, %d, (%s.data != capn_val%d.data) ? %s : capn_null);\n",
					ptr, f->f.slot.offset, pvar, (int)f->v.intval, pvar);
		} else {
			g_nullused = 1;
			str_addf(func, "capn_setp(%s, %d, (%s.data != capn_val%d.p.data) ? %s : capn_null);\n",
					ptr, f->f.slot.offset, pvar, (int)f->v.intval, pvar);
		}
		break;
	default:
		break;
	}
}

/* The CAPN_ELEM name for a List(T) element, or NULL for a struct. */
static const char *list_elem_size(Type_ptr elem) {
	struct Type t;
	read_Type(&t, elem);
	switch (t.which) {
	case Type__void:
		return "CAPN_ELEM_VOID";
	case Type__bool:
		return "CAPN_ELEM_BIT";
	case Type_int8:
	case Type_uint8:
		return "CAPN_ELEM_BYTE";
	case Type_int16:
	case Type_uint16:
	case Type__enum:
		return "CAPN_ELEM_2_BYTES";
	case Type_int32:
	case Type_uint32:
	case Type_float32:
		return "CAPN_ELEM_4_BYTES";
	case Type_int64:
	case Type_uint64:
	case Type_float64:
		return "CAPN_ELEM_8_BYTES";
	case Type__struct:
		return NULL;
	default:
		return "CAPN_ELEM_POINTER";
	}
}

static void get_member(struct str *func, struct field *f, const char *ptr, const char *tab, const char *var, int resolve) {
	const char *xor = xor_member(f);
	const char *pvar = ptr_member(f, var);

	if (f->v.t.which == Type__void)
		return;

	str_add(func, tab, -1);

	switch (f->v.t.which) {
	case Type__bool:
		str_addf(func, "%s = (capn_read8(%s, %d) & %d) != %d;\n",
				var, ptr, f->f.slot.offset/8, 1 << (f->f.slot.offset%8), ((int)f->v.intval) << (f->f.slot.offset%8));
		return;
	case Type_int8:
		str_addf(func, "%s = (int8_t) ((int8_t)capn_read8(%s, %d))%s;\n", var, ptr, f->f.slot.offset, xor);
		return;
	case Type_int16:
		str_addf(func, "%s = (int16_t) ((int16_t)capn_read16(%s, %d))%s;\n", var, ptr, 2*f->f.slot.offset, xor);
		return;
	case Type_int32:
		str_addf(func, "%s = (int32_t) ((int32_t)capn_read32(%s, %d))%s;\n", var, ptr, 4*f->f.slot.offset, xor);
		return;
	case Type_int64:
		str_addf(func, "%s = (int64_t) ((int64_t)(capn_read64(%s, %d))%s);\n", var, ptr, 8*f->f.slot.offset, xor);
		return;
	case Type_uint8:
		str_addf(func, "%s = capn_read8(%s, %d)%s;\n", var, ptr, f->f.slot.offset, xor);
		return;
	case Type_uint16:
		str_addf(func, "%s = capn_read16(%s, %d)%s;\n", var, ptr, 2*f->f.slot.offset, xor);
		return;
	case Type_uint32:
		str_addf(func, "%s = capn_read32(%s, %d)%s;\n", var, ptr, 4*f->f.slot.offset, xor);
		return;
	case Type_uint64:
		str_addf(func, "%s = capn_read64(%s, %d)%s;\n", var, ptr, 8*f->f.slot.offset, xor);
		return;
	case Type_float32:
		str_addf(func, "%s = capn_to_f32(capn_read32(%s, %d)%s);\n", var, ptr, 4*f->f.slot.offset, xor);
		return;
	case Type_float64:
		str_addf(func, "%s = capn_to_f64(capn_read64(%s, %d)%s);\n", var, ptr, 8*f->f.slot.offset, xor);
		return;
	case Type__enum:
		str_addf(func, "%s = (%s)(int) capn_read16(%s, %d)%s;\n", var, f->v.tname, ptr, 2*f->f.slot.offset, xor);
		return;
	case Type_text:
		if (!f->v.intval)
			g_val0used = 1;
		str_addf(func, "%s = capn_get_text(%s, %d, capn_val%d);\n", var, ptr, f->f.slot.offset, (int)f->v.intval);
		return;

	case Type_data:
		str_addf(func, "%s = capn_get_data(%s, %d);\n", var, ptr, f->f.slot.offset);
		break;
	case Type__struct:
	case Type__interface:
	case Type_anyPointer:
	case Type__list:
		str_addf(func, "%s = capn_getp(%s, %d, %d);\n", pvar, ptr, f->f.slot.offset, resolve);
		/* A getter reads the field as C++ getFoo() does, which
		 * throws on a pointer of the wrong kind. */
		if (resolve && f->v.t.which == Type__struct)
			str_addf(func, "%scapn_resolve_struct(&%s);\n", tab, pvar);
		if (resolve && f->v.t.which == Type__interface)
			str_addf(func, "%scapn_resolve_interface(&%s);\n", tab, pvar);
		if (resolve && f->v.t.which == Type__list) {
			const char *elem = list_elem_size(f->v.t._list.elementType);
			if (elem)
				str_addf(func, "%scapn_resolve_list(&%s, %s);\n", tab, pvar, elem);
			else
				str_addf(func, "%scapn_resolve_struct_list(&%s);\n", tab, pvar);
		}
		/* read_ leaves the pointer word unresolved. A zero word
		 * is the null that a default replaces. A word that is
		 * present stays unread until that field is fetched. */
		if (!resolve)
			str_addf(func,
				"if (%s.type == CAPN_FAR_POINTER && %s.data != NULL && *(const uint64_t*)%s.data == 0) %s.type = CAPN_NULL;\n",
				pvar, pvar, pvar, pvar);
		break;
	default:
		return;
	}

	if (f->v.intval) {
		str_addf(func, "%sif (!%s.type) {\n", tab, pvar);
		str_addf(func, "%s\t%s = capn_val%d;\n", tab, var, (int)f->v.intval);
		str_addf(func, "%s}\n", tab);
	}
}

struct strings {
	struct str ftab;
	struct str dtab;
	struct str get;
	struct str set;
	struct str encoder;
	struct str decoder;
	struct str freeup;
	struct str enums;
	struct str decl;
	struct str var;
	struct str pub_get;
	struct str pub_get_header;
	struct str pub_set;
	struct str pub_set_header;
};

static const char *field_name(struct field *f) {
	static struct str buf = STR_INIT;
	static const char *reserved[] = {
		/* C++11 reserved words */
		"alignas", "alignof", "and", "and_eq", "asm",
		"auto", "bitand", "bitor", "bool", "break",
		"case", "catch", "char", "char16_t", "char32_t",
		"class", "compl", "const", "constexpr", "const_cast",
		"continue", "decltype", "default", "delete", "do",
		"double", "dynamic_cast", "else", "enum", "explicit",
		"export", "extern", "false", "float", "for",
		"friend", "goto", "if", "inline", "int",
		"long", "mutable", "namespace", "new", "noexcept",
		"not", "not_eq", "nullptr", "operator", "or",
		"or_eq", "private", "protected", "public", "register",
		"reinterpret_cast", "return", "short", "signed", "sizeof",
		"static", "static_assert", "static_cast", "struct", "switch",
		"template", "this", "thread_local", "throw", "true",
		"try", "typedef", "typeid", "typename", "union",
		"unsigned", "using", "virtual", "void", "volatile",
		"wchar_t", "while", "xor", "xor_eq",
		/* COM reserved words */
		"interface", "module", "import",
		/* capn reserved otherwise Value_ptr enum and type collide */
		"ptr", "list",
		/* C11 keywords not reserved in C++ */
		"restrict", "_Alignas", "_Alignof", "_Atomic", "_Bool",
		"_Complex", "_Generic", "_Imaginary", "_Noreturn", "_Static_assert",
		"_Thread_local",
		/* capn reserved for parameter names */
		"p",
		/* the discriminant member of a struct with a union */
		"which",
		/* object-like macros from libc and the compiler that would
		 * expand inside a member declaration */
		"errno", "stdin", "stdout", "stderr", "unix", "linux", "i386",
		"noreturn", "complex", "imaginary",
	};

	size_t i;
	const char *s = f->f.name.str;
	for (i = 0; i < sizeof(reserved)/sizeof(reserved[0]); i++) {
		if (!strcmp(s, reserved[i])) {
			return strf(&buf, "_%s", s);
		}
	}

	return s;
}

static void union_block(struct strings *s, struct field *f) {
	static struct str buf = STR_INIT;
	str_add(&s->ftab, "\t", -1);
	set_member(&s->set, f, "p.p", s->ftab.str, strf(&buf, "%s%s", s->var.str, field_name(f)));
	get_member(&s->get, f, "p.p", s->ftab.str, strf(&buf, "%s%s", s->var.str, field_name(f)), 0);
	str_addf(&s->set, "%sbreak;\n", s->ftab.str);
	str_addf(&s->get, "%sbreak;\n", s->ftab.str);
	str_setlen(&s->ftab, s->ftab.len-1);
}

static void codec_union_member(struct strings *s, struct field *f) {
	struct str var1 = STR_INIT;
	struct str var2 = STR_INIT;
	const char *mapname = get_mapname(f->f.annotations);
	const char *prefix = s->var.str + 3; /* strip "s->" */
	const char *fname = field_name(f);

	if (mapname == NULL)
		mapname = fname;

	strf(&var1, "%s%s", prefix, fname);
	strf(&var2, "%s%s", prefix, mapname);

	str_add(&s->ftab, "\t", -1);
	encode_member(&g_ctx, &s->encoder, f, s->ftab.str, var1.str, var2.str);
	str_addf(&s->encoder, "%sbreak;\n", s->ftab.str);
	decode_member(&g_ctx, &s->decoder, f, s->ftab.str, var1.str, var2.str);
	str_addf(&s->decoder, "%sbreak;\n", s->ftab.str);
	free_member(&g_ctx, &s->freeup, f, s->ftab.str, var1.str, var2.str);
	str_addf(&s->freeup, "%sbreak;\n", s->ftab.str);
	str_setlen(&s->ftab, s->ftab.len-1);
	str_release(&var1);
	str_release(&var2);
}

static int in_union(struct field *f) {
	return f->f.discriminantValue != 0xFFFF;
}

static void union_cases(struct strings *s, struct node *n, struct field *first_field, int mask) {
	struct field *f;

	for (f = first_field; f < n->fields + capn_len(n->n._struct.fields) && in_union(f); f++) {

		if (f->f.which != Field_slot)
			continue;
		if (f->v.ptrval.type || f->v.intval)
			continue;
		if ((mask & (1 << f->v.t.which)) == 0)
			continue;

		str_addf(&s->set, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
		str_addf(&s->get, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
		if (g_codecgen) {
			str_addf(&s->encoder, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
			str_addf(&s->decoder, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
			str_addf(&s->freeup, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
			codec_union_member(s, f);
		}
		/* One block per field: same C type may overlay on the
		 * wire, but each C union member is a distinct slot. */
		union_block(s, f);
	}
}

static void declare_slot(struct strings *s, struct field *f) {
	switch (f->v.t.which) {
	case Type__void:
		break;
	case Type__bool:
		str_addf(&s->decl, "%s%s %s : 1;\n", s->dtab.str, f->v.tname, field_name(f));
		break;
	default:
		str_addf(&s->decl, "%s%s %s;\n", s->dtab.str, f->v.tname, field_name(f));
		break;
	}
}

static void define_group(struct strings *s, struct node *n, const char *group_name, bool enclose_unions,
		const char *extattr, const char *extattr_space, const char *uniontag);

static int is_pointer_slot(struct field *f);
static void define_union_has_function(struct node *node, struct field *field,
		struct strings *s, const char *extattr, const char *extattr_space);

static void do_union(struct strings *s, struct node *n, struct field *first_field, const char *union_name,
		const char *extattr, const char *extattr_space, const char *uniontag) {
	int tagoff = 2 * n->n._struct.discriminantOffset;
	struct field *f;
	static struct str tag = STR_INIT;
	struct str enums = STR_INIT;
	int union_start, union_body;

	str_reset(&tag);

	if (union_name) {
		str_addf(&tag, "%.*s_which", s->var.len - 1, s->var.str);
		str_addf(&enums, "enum %s_which {", n->name.str);
		str_addf(&s->decl, "%senum %s_which %s_which;\n", s->dtab.str, n->name.str, union_name);
		str_addf(&s->get, "%s%s = (enum %s_which)(int) capn_read16(p.p, %d);\n",
				s->ftab.str, tag.str, n->name.str, tagoff);
	} else {
		str_addf(&tag, "%swhich", s->var.str);
		str_addf(&enums, "enum %s_which {", n->name.str);
		str_addf(&s->decl, "%senum %s_which which;\n", s->dtab.str, n->name.str);
		str_addf(&s->get, "%s%s = (enum %s_which)(int) capn_read16(p.p, %d);\n",
				s->ftab.str, tag.str, n->name.str, tagoff);
	}

	str_addf(&s->set, "%scapn_write16(p.p, %d, %s);\n", s->ftab.str, tagoff, tag.str);
	str_addf(&s->set, "%sswitch (%s) {\n", s->ftab.str, tag.str);
	str_addf(&s->get, "%sswitch (%s) {\n", s->ftab.str, tag.str);

	if (g_codecgen) {
		struct str dtag = STR_INIT;
		char *p = strstr(tag.str, "->");
		if (p == NULL) {
			fprintf(stderr, "bad variable\n");
			exit(2);
		}
		strf(&dtag, "d%s", p);
		str_addf(&s->encoder, "%sswitch (%s) {\n", s->ftab.str, dtag.str);
		str_addf(&s->decoder, "%sswitch (%s) {\n", s->ftab.str, tag.str);
		if (uniontag && uniontag[0])
			str_addf(&s->freeup, "%sswitch (%s) {\n", s->ftab.str, uniontag);
		else
			str_addf(&s->freeup, "%sswitch (%s) {\n", s->ftab.str, dtag.str);
		str_release(&dtag);
	}

	/* Zero-default slots, one C-type mask at a time. Each field
	 * keeps its own case and member; do not fold onto the last
	 * same-type slot. */
	union_cases(s, n, first_field, (1 << Type__bool));
	union_cases(s, n, first_field, (1 << Type__enum));
	union_cases(s, n, first_field, (1 << Type_int8) | (1 << Type_uint8));
	union_cases(s, n, first_field, (1 << Type_int16) | (1 << Type_uint16));
	union_cases(s, n, first_field, (1 << Type_int32) | (1 << Type_uint32) | (1 << Type_float32));
	union_cases(s, n, first_field, (1 << Type_int64) | (1 << Type_uint64) | (1 << Type_float64));
	union_cases(s, n, first_field, (1 << Type_text));
	union_cases(s, n, first_field, (1 << Type_data));
	union_cases(s, n, first_field, (1 << Type__struct) | (1 << Type__interface) | (1 << Type_anyPointer) | (1 << Type__list));

	union_start = s->decl.len;
	str_addf(&s->decl, "%scapnp_nowarn union {\n", s->dtab.str);
	union_body = s->decl.len;
	str_add(&s->dtab, "\t", -1);

	/* when we have defaults or groups we have to emit each case separately */
	for (f = first_field; f < n->fields + capn_len(n->n._struct.fields) && in_union(f); f++) {
		if (f > first_field) {
			str_addf(&enums, ",");
		}

		str_addf(&enums, "\n\t%s_%s = %d", n->name.str, field_name(f), f->f.discriminantValue);

		switch (f->f.which) {
		case Field_group:
			str_addf(&s->get, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
			str_addf(&s->set, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
			if (g_codecgen) {
				str_addf(&s->encoder, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
				str_addf(&s->decoder, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
				str_addf(&s->freeup, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
			}
			str_add(&s->ftab, "\t", -1);
			// When we add a union inside a union, we need to enclose it in its
			// own struct so that its members do not overwrite its own
			// discriminant.
			define_group(s, f->group, field_name(f), true, extattr, extattr_space, uniontag);
			str_addf(&s->get, "%sbreak;\n", s->ftab.str);
			str_addf(&s->set, "%sbreak;\n", s->ftab.str);
			if (g_codecgen) {
				str_addf(&s->encoder, "%sbreak;\n", s->ftab.str);
				str_addf(&s->decoder, "%sbreak;\n", s->ftab.str);
				str_addf(&s->freeup, "%sbreak;\n", s->ftab.str);
			}
			str_setlen(&s->ftab, s->ftab.len-1);
			break;

		case Field_slot:
			declare_slot(s, f);
			if (f->v.ptrval.type || f->v.intval) {
				str_addf(&s->get, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
				str_addf(&s->set, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
				if (g_codecgen) {
					str_addf(&s->encoder, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
					str_addf(&s->decoder, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
					str_addf(&s->freeup, "%scase %s_%s:\n", s->ftab.str, n->name.str, field_name(f));
				}
				union_block(s, f);
				if (g_codecgen)
					codec_union_member(s, f);
			}
			break;

		default:
			break;
		}
	}

	str_setlen(&s->dtab, s->dtab.len - 1);

	/* A union whose members are all Void has nothing to store, and an
	 * empty union is not valid ISO C. */
	if (s->decl.len == union_body) {
		str_setlen(&s->decl, union_start);
	} else if (union_name) {
		str_addf(&s->decl, "%s} %s;\n", s->dtab.str, union_name);
	} else {
		str_addf(&s->decl, "%s};\n", s->dtab.str);
	}

	str_addf(&s->get, "%sdefault:\n%s\tbreak;\n%s}\n", s->ftab.str, s->ftab.str, s->ftab.str);
	str_addf(&s->set, "%sdefault:\n%s\tbreak;\n%s}\n", s->ftab.str, s->ftab.str, s->ftab.str);

	if (g_codecgen) {
		str_addf(&s->encoder, "%sdefault:\n%s\tbreak;\n%s}\n", s->ftab.str, s->ftab.str, s->ftab.str);
		str_addf(&s->decoder, "%sdefault:\n%s\tbreak;\n%s}\n", s->ftab.str, s->ftab.str, s->ftab.str);
		str_addf(&s->freeup, "%sdefault:\n%s\tbreak;\n%s}\n", s->ftab.str, s->ftab.str, s->ftab.str);
	}

	str_addf(&enums, "\n};\n");
	str_add(&s->enums, enums.str, enums.len);
	str_release(&enums);

	/* Pointer members of this struct's union. A group has no _ptr,
	 * so this uses the same gate as the non-union has accessors. */
	if (g_fieldgetset &&
	    !(n->n.which == Node__struct && n->n._struct.isGroup)) {
		for (f = first_field;
		     f < n->fields + capn_len(n->n._struct.fields) && in_union(f);
		     f++) {
			if (f->f.which == Field_slot && is_pointer_slot(f))
				define_union_has_function(n, f, s, extattr, extattr_space);
		}
	}
}

static void define_field(struct strings *s, struct field *f, const char *extattr, const char *extattr_space) {
	static struct str buf = STR_INIT;

	switch (f->f.which) {
	case Field_slot:
		declare_slot(s, f);
		set_member(&s->set, f, "p.p", s->ftab.str, strf(&buf, "%s%s", s->var.str, field_name(f)));
		get_member(&s->get, f, "p.p", s->ftab.str, strf(&buf, "%s%s", s->var.str, field_name(f)), 0);
		if (g_codecgen) {
			struct str codec_var = STR_INIT;
			const char *mapname = get_mapname(f->f.annotations);
			/* s->var.str is "s->prefix.", strip "s->" to get the group path */
			const char *group_prefix = s->var.str + 3;
			strf(&codec_var, "%s%s", group_prefix, field_name(f));
			encode_member(&g_ctx, &s->encoder, f, s->ftab.str, codec_var.str, mapname);
			decode_member(&g_ctx, &s->decoder, f, s->ftab.str, codec_var.str, mapname);
			free_member(&g_ctx, &s->freeup, f, s->ftab.str, codec_var.str, mapname);
			str_release(&codec_var);
		}
		break;

	case Field_group:
		if (g_codecgen) {
			struct str uniontagvar = STR_INIT;
			struct str gnamebuf = STR_INIT;
			strf(&gnamebuf, "%s", field_name(f));
			if (f->group != NULL) {
				int flen = capn_len(f->group->n._struct.fields);
				int ulen = f->group->n._struct.discriminantCount;
				if ((ulen == flen) && (ulen > 0) && gnamebuf.str != NULL) {
					char *uniontag = (char *)get_mapuniontag(f->f.annotations);
					struct str tbuf = STR_INIT;
					if (uniontag != NULL)
						str_add(&tbuf, uniontag, -1);
					else
						strf(&tbuf, "%s_which", gnamebuf.str);
					str_addf(&s->encoder, "\td->%s_which = s->%s;\n", gnamebuf.str, tbuf.str);
					str_addf(&s->decoder, "\td->%s = s->%s_which;\n", tbuf.str, gnamebuf.str);
					strf(&uniontagvar, "d->%s", tbuf.str);
					str_release(&tbuf);
				}
			}
			define_group(s, f->group, gnamebuf.str, false, extattr, extattr_space, uniontagvar.str);
			str_release(&uniontagvar);
			str_release(&gnamebuf);
		} else {
			define_group(s, f->group, field_name(f), false, extattr, extattr_space, NULL);
		}
		break;
	}
}

static void define_getter_functions(struct node* node, struct field* field,
                        struct strings* s, const char *extattr, const char *extattr_space)
{
        /**
         * define getter
         */
        str_addf(&s->pub_get_header, "\n%s%s%s %s_get_%s(%s_ptr p);\n",
                 extattr, extattr_space,
                 field->v.tname, node->name.str,
                 field_name(field), node->name.str);
        str_addf(&s->pub_get, "\n%s%s%s %s_get_%s(%s_ptr p)\n",
                 extattr, extattr_space,
                 field->v.tname, node->name.str,
                 field_name(field), node->name.str);
        struct str getter_body = STR_INIT;
        get_member(&getter_body, field, "p.p", s->ftab.str, field_name(field), 1);
		str_addf(&s->pub_get, "{\n");
        str_addf(&s->pub_get, "%scapn_resolve_struct(&p.p);\n", s->ftab.str);
        str_addf(&s->pub_get, "%s%s %s;\n", s->ftab.str, field->v.tname, field_name(field));
        str_addf(&s->pub_get, "%s", getter_body.str);
        str_release(&getter_body);
        str_addf(&s->pub_get, "%sreturn %s;\n}\n", s->ftab.str,
                 field_name(field));
}

static void define_setter_functions(struct node* node, struct field* field,
                        struct strings* s, const char *extattr, const char *extattr_space)
{
        str_addf(&s->pub_set_header, "\n%s%svoid %s_set_%s(%s_ptr p, %s %s);\n",
                 extattr, extattr_space,
                 node->name.str,
                 field_name(field), node->name.str, field->v.tname,
                 field_name(field));
        str_addf(&s->pub_set, "\n%s%svoid %s_set_%s(%s_ptr p, %s %s)\n",
                 extattr, extattr_space,
                 node->name.str,
                 field_name(field), node->name.str, field->v.tname,
                 field_name(field));
        struct str setter_body = STR_INIT;
        set_member(&setter_body, field, "p.p", s->ftab.str, field_name(field));
        str_addf(&s->pub_set, "{\n");
        str_addf(&s->pub_set, "%scapn_resolve(&p.p);\n", s->ftab.str);
        str_add(&s->pub_set, setter_body.str, setter_body.len);
        str_addf(&s->pub_set, "}\n");
        str_release(&setter_body);
}

static int is_pointer_slot(struct field *f)
{
	switch (f->v.t.which) {
	case Type_text:
	case Type_data:
	case Type__struct:
	case Type__interface:
	case Type__list:
	case Type_anyPointer:
		return 1;
	default:
		return 0;
	}
}

static void define_has_function(struct node* node, struct field* field,
                        struct strings* s, const char *extattr, const char *extattr_space)
{
	/* C++ hasFoo(): nonzero iff the wire pointer is not CAPN_NULL.
	 * get_/read_ still substitute schema defaults. */
	str_addf(&s->pub_get_header, "\n%s%sint %s_has_%s(%s_ptr p);\n",
	         extattr, extattr_space,
	         node->name.str, field_name(field), node->name.str);
	str_addf(&s->pub_get, "\n%s%sint %s_has_%s(%s_ptr p)\n",
	         extattr, extattr_space,
	         node->name.str, field_name(field), node->name.str);
	str_addf(&s->pub_get, "{\n");
	str_addf(&s->pub_get, "%scapn_resolve_struct(&p.p);\n", s->ftab.str);
	str_addf(&s->pub_get, "%scapn_ptr %s;\n", s->ftab.str, field_name(field));
	str_addf(&s->pub_get, "%s%s = capn_getp(p.p, %d, 1);\n",
	         s->ftab.str, field_name(field), field->f.slot.offset);
	str_addf(&s->pub_get, "%sreturn %s.type != CAPN_NULL;\n}\n",
	         s->ftab.str, field_name(field));
}

static void define_union_has_function(struct node* node, struct field* field,
                        struct strings* s, const char *extattr, const char *extattr_space)
{
	/* C++ Reader::hasX() on a union pointer: which() selects this
	 * member, and the wire pointer is not CAPN_NULL. */
	int tagoff = 2 * node->n._struct.discriminantOffset;

	str_addf(&s->pub_get_header, "\n%s%sint %s_has_%s(%s_ptr p);\n",
	         extattr, extattr_space,
	         node->name.str, field_name(field), node->name.str);
	str_addf(&s->pub_get, "\n%s%sint %s_has_%s(%s_ptr p)\n",
	         extattr, extattr_space,
	         node->name.str, field_name(field), node->name.str);
	str_addf(&s->pub_get, "{\n");
	str_addf(&s->pub_get, "%scapn_resolve_struct(&p.p);\n", s->ftab.str);
	str_addf(&s->pub_get, "%sif ((enum %s_which)(int) capn_read16(p.p, %d) != %s_%s)\n",
	         s->ftab.str, node->name.str, tagoff,
	         node->name.str, field_name(field));
	str_addf(&s->pub_get, "%s\treturn 0;\n", s->ftab.str);
	str_addf(&s->pub_get, "%scapn_ptr %s;\n", s->ftab.str, field_name(field));
	str_addf(&s->pub_get, "%s%s = capn_getp(p.p, %d, 1);\n",
	         s->ftab.str, field_name(field), field->f.slot.offset);
	str_addf(&s->pub_get, "%sreturn %s.type != CAPN_NULL;\n}\n",
	         s->ftab.str, field_name(field));
}

static void define_group(struct strings *s, struct node *n, const char *group_name, bool enclose_unions,
		const char *extattr, const char *extattr_space, const char *uniontag) {
	struct field *f;
	int flen = capn_len(n->n._struct.fields);
	int ulen = n->n._struct.discriminantCount;
	/* named union is where all group members are in the union */
	int named_union = (group_name && ulen == flen && ulen > 0);
	int named_struct = (group_name && !named_union);
	int empty = 1;

	for (f = n->fields; f < n->fields + flen; f++) {
		/* group.typeId shares storage with slot.type: on ILP32 its
		 * high half overwrites the capn_ptr. A group field is Void here. */
		if (f->f.which != Field_slot) {
			Type_ptr no_type;
			Value_ptr no_value;
			memset(&no_type, 0, sizeof no_type);
			memset(&no_value, 0, sizeof no_value);
			decode_value(&f->v, no_type, no_value, NULL);
		} else {
			decode_value(&f->v, f->f.slot.type, f->f.slot.defaultValue, NULL);
		}
		if (f->v.t.which != Type__void)
			empty = 0;
	}

	if (named_struct && empty) {
		str_addf(&s->decl, "%s/* struct { -empty- } %s; */\n", s->dtab.str, group_name);
		return;
	}

	if (named_struct) {
		str_addf(&s->decl, "%scapnp_nowarn struct {\n", s->dtab.str);
		str_add(&s->dtab, "\t", 1);
	}

	if (group_name) {
		str_addf(&s->var, "%s.", group_name);
	}

	/* fields before the union members */
	for (f = n->fields; f < n->fields + flen && !in_union(f); f++) {
		define_field(s, f, extattr, extattr_space);

		if (!g_fieldgetset) {
			continue;
		}

		if ((n->n.which == Node__struct && n->n._struct.isGroup)) {
			// Don't emit in-place getters and setters for groups because they
			// are defined as anonymous structs inside their parent struct.
			// We could do it, but nested structs shouldn't be accessed
			// in-place anyway.
			continue;
		}

		if (f->v.t.which == Type__void) {
			continue;
		}

		define_getter_functions(n, f, s, extattr, extattr_space);
		if (is_pointer_slot(f))
			define_has_function(n, f, s, extattr, extattr_space);
		define_setter_functions(n, f, s, extattr, extattr_space);
	}

	if (ulen > 0) {
		if (enclose_unions)
		{
			// When we are already inside a union, so we need to enclose the union
			// with its disciminant.
			str_addf(&s->decl, "%scapnp_nowarn struct {\n", s->dtab.str);
			str_add(&s->dtab, "\t", 1);
		}

		const bool keep_union_name = named_union && !enclose_unions;

		do_union(s, n, f, keep_union_name ? group_name : NULL, extattr, extattr_space, uniontag);

		while (f < n->fields + flen && in_union(f))
			f++;

		/* fields after the unnamed union */
		for (;f < n->fields + flen; f++) {
			define_field(s, f, extattr, extattr_space);
		}

		if (enclose_unions)
		{
			str_setlen(&s->dtab, s->dtab.len-1);
			str_addf(&s->decl, "%s} %s;\n", s->dtab.str, group_name);
		}
	}

	if (named_struct) {
		str_setlen(&s->dtab, s->dtab.len-1);
		str_addf(&s->decl, "%s} %s;\n", s->dtab.str, group_name);
	}

	if (group_name) {
		str_setlen(&s->var, s->var.len - strlen(group_name) - 1);
	}
}

static void strings_init(struct strings *s) {
	memset(s, 0, sizeof *s);
	s->ftab = (struct str)STR_INIT;
	s->dtab = (struct str)STR_INIT;
	s->get = (struct str)STR_INIT;
	s->set = (struct str)STR_INIT;
	s->encoder = (struct str)STR_INIT;
	s->decoder = (struct str)STR_INIT;
	s->freeup = (struct str)STR_INIT;
	s->enums = (struct str)STR_INIT;
	s->decl = (struct str)STR_INIT;
	s->var = (struct str)STR_INIT;
	s->pub_get = (struct str)STR_INIT;
	s->pub_get_header = (struct str)STR_INIT;
	s->pub_set = (struct str)STR_INIT;
	s->pub_set_header = (struct str)STR_INIT;
}

static void strings_release(struct strings *s) {
	str_release(&s->ftab);
	str_release(&s->dtab);
	str_release(&s->get);
	str_release(&s->set);
	str_release(&s->encoder);
	str_release(&s->decoder);
	str_release(&s->freeup);
	str_release(&s->enums);
	str_release(&s->decl);
	str_release(&s->var);
	str_release(&s->pub_get);
	str_release(&s->pub_get_header);
	str_release(&s->pub_set);
	str_release(&s->pub_set_header);
}

static void define_struct(struct node *n, const char *extattr, const char *extattr_space) {
	struct strings s;
	int i;

	strings_init(&s);

	str_add(&s.dtab, "\t", -1);
	str_add(&s.ftab, "\t", -1);
	str_add(&s.var, "s->", -1);

	if (g_codecgen) {
		if (n->n._struct.discriminantCount > 0) {
			const char *uniontag = get_mapuniontag(n->n.annotations);
			const char *tagname = uniontag ? uniontag : "which";
			str_addf(&s.encoder, "\td->which = s->%s;\n", tagname);
			str_addf(&s.decoder, "\td->%s = s->which;\n", tagname);
		}
	}

	define_group(&s, n, NULL, false, extattr, extattr_space, NULL);

	str_add(&HDR, s.enums.str, s.enums.len);

	str_addf(&HDR, "\n%sstruct %s%s%s {\n",
			s.decl.len == 0 ? "capnp_nowarn " : "",
			extattr, extattr_space,
			n->name.str);
	if (s.decl.len == 0) {
		/* A schema struct with no fields (rpc-twoparty.capnp declares
		 * RecipientId and ThirdPartyCapId that way) would emit an empty
		 * struct, which C does not allow and MSVC rejects outright.
		 * The member is padding: such a struct carries no wire data, so
		 * nothing reads or writes it. */
		str_addf(&HDR, "\tchar _capnp_empty_struct_padding;\n");
	} else {
		str_add(&HDR, s.decl.str, s.decl.len);
	}
	str_addf(&HDR, "};\n");

	for (i = capn_len(n->n.annotations)-1; i >= 0; i--) {
		struct Annotation a;
		struct Value v;
		get_Annotation(&a, n->n.annotations, i);
		read_Value(&v, a.value);

		switch (a.id) {
		case 0xcefaf27713042144UL:
			if (v.which != Value_text) {
				fprintf(stderr, "schema breakage on $C::typedefto annotation\n");
				exit(2);
			}

			str_addf(&HDR, "\ntypedef struct %s %s;\n", n->name.str, v.text.str);
			break;
		}
	}

	str_addf(&SRC, "\n%s%s%s_ptr new_%s(struct capn_segment *s) {\n", extattr, extattr_space, n->name.str, n->name.str);
	str_addf(&SRC, "\t%s_ptr p;\n", n->name.str);
	str_addf(&SRC, "\tp.p = capn_new_struct(s, %d, %d);\n", 8*n->n._struct.dataWordCount, n->n._struct.pointerCount);
	str_addf(&SRC, "\treturn p;\n");
	str_addf(&SRC, "}\n");

	// adding the ability to get the structure size
	str_addf(&HDR, "\nstatic const size_t %s_word_count = %d;\n", n->name.str, n->n._struct.dataWordCount);
	str_addf(&HDR, "\nstatic const size_t %s_pointer_count = %d;\n", n->name.str, n->n._struct.pointerCount);
	str_addf(&HDR, "\nstatic const size_t %s_struct_bytes_count = %d;\n\n", n->name.str, 8 * (n->n._struct.pointerCount + n->n._struct.dataWordCount));

	str_addf(&SRC, "%s%s%s_list new_%s_list(struct capn_segment *s, int len) {\n", extattr, extattr_space, n->name.str, n->name.str);
	str_addf(&SRC, "\t%s_list p;\n", n->name.str);
	str_addf(&SRC, "\tp.p = capn_new_struct_list(s, len, %d, %d);\n", 8*n->n._struct.dataWordCount, n->n._struct.pointerCount);
	str_addf(&SRC, "\treturn p;\n");
	str_addf(&SRC, "}\n");

	str_addf(&SRC, "%s%svoid read_%s(struct %s *s capnp_unused, %s_ptr p) {\n", extattr, extattr_space, n->name.str, n->name.str, n->name.str);
	str_addf(&SRC, "\tcapn_resolve_struct(&p.p);\n\tcapnp_use(s);\n");
	str_add(&SRC, s.get.str, s.get.len);
	str_addf(&SRC, "}\n");

	str_addf(&SRC, "%s%svoid write_%s(const struct %s *s capnp_unused, %s_ptr p) {\n", extattr, extattr_space, n->name.str, n->name.str, n->name.str);
	str_addf(&SRC, "\tcapn_resolve(&p.p);\n\tcapnp_use(s);\n");
	str_add(&SRC, s.set.str, s.set.len);
	str_addf(&SRC, "}\n");

	str_addf(&SRC, "%s%svoid get_%s(struct %s *s, %s_list l, int i) {\n", extattr, extattr_space, n->name.str, n->name.str, n->name.str);
	str_addf(&SRC, "\t%s_ptr p;\n", n->name.str);
	str_addf(&SRC, "\tcapn_resolve_struct_list(&l.p);\n");
	str_addf(&SRC, "\tp.p = capn_getp(l.p, i, 0);\n");
	str_addf(&SRC, "\tread_%s(s, p);\n", n->name.str);
	str_addf(&SRC, "}\n");

	str_addf(&SRC, "%s%svoid set_%s(const struct %s *s, %s_list l, int i) {\n", extattr, extattr_space, n->name.str, n->name.str, n->name.str);
	str_addf(&SRC, "\t%s_ptr p;\n", n->name.str);
	str_addf(&SRC, "\tp.p = capn_getp(l.p, i, 0);\n");
	str_addf(&SRC, "\twrite_%s(s, p);\n", n->name.str);
	str_addf(&SRC, "}\n");

	if (g_codecgen) {
		const char *mapname = get_mapname(n->n.annotations);
		struct str buf = STR_INIT;

		if (mapname == NULL)
			strf(&buf, "struct %s_", n->name.str);
		else
			str_add(&buf, mapname, -1);

		str_addf(&SRC, "\nvoid encode_%s(struct capn_segment *cs capnp_unused,struct %s *d, %s *s) {\n",
			 n->name.str, n->name.str, buf.str);
		str_addf(&SRC, "%s\n", s.encoder.str ? s.encoder.str : "");
		str_addf(&SRC, "}\n");
		str_addf(&SRC, "\nvoid decode_%s(%s *d, struct %s *s) {\n",
			 n->name.str, buf.str, n->name.str);
		str_addf(&SRC, "%s\n", s.decoder.str ? s.decoder.str : "");
		str_addf(&SRC, "}\n");
		str_addf(&SRC, "\nvoid free_%s(%s *d) {\n", n->name.str, buf.str);
		/* A struct with only scalars never fills freeup; glibc
		 * printf("%s", NULL) would emit the token (null). */
		if (s.freeup.str && s.freeup.len)
			str_addf(&SRC, "%s\n", s.freeup.str);
		else
			str_addf(&SRC, "\tcapnp_use(d);\n");
		str_addf(&SRC, "}\n");
		str_release(&buf);
	}

	str_add(&SRC, s.pub_get.str, s.pub_get.len);
	str_add(&SRC, s.pub_set.str, s.pub_set.len);

	str_add(&HDR, s.pub_get_header.str, s.pub_get_header.len);
	str_add(&HDR, s.pub_set_header.str, s.pub_set_header.len);
	strings_release(&s);
}

static void emit_branded_body(struct node *n, Brand_ptr brand, const char *name);

static void brand_fields(struct node *inst, int orig_len);

/* define_group decodes into the group node it is given, so a brand
 * types its own copy of each group and leaves the schema node alone. */
static struct node *brand_group(struct node *g, const struct node *owner, int orig_len) {
	struct node *c = calloc(1, sizeof *c);
	int flen = capn_len(g->n._struct.fields);
	if (c == NULL) {
		fprintf(stderr, "out of memory branding a group\n");
		exit(2);
	}
	*c = *g;
	c->name = (struct str) STR_INIT;
	str_add(&c->name, owner->name.str, owner->name.len);
	if (g->name.len >= orig_len)
		str_add(&c->name, g->name.str + orig_len, g->name.len - orig_len);
	c->fields = calloc(flen > 0 ? (size_t) flen : 1, sizeof c->fields[0]);
	if (c->fields == NULL) {
		fprintf(stderr, "out of memory branding a group\n");
		exit(2);
	}
	brand_fields(c, g->name.len);
	return c;
}

/* orig_len is the length of the unbranded name of inst. */
static void brand_fields(struct node *inst, int orig_len) {
	int j, flen = capn_len(inst->n._struct.fields);
	for (j = 0; j < flen; j++)
		decode_field(inst->fields, inst->n._struct.fields, j);
	for (j = 0; j < flen; j++) {
		if (inst->fields[j].group != NULL)
			inst->fields[j].group = brand_group(inst->fields[j].group, inst, orig_len);
	}
}

static void brand_fields_release(struct node *inst) {
	int j, flen = capn_len(inst->n._struct.fields);
	for (j = 0; j < flen; j++) {
		struct node *g = inst->fields[j].group;
		str_release(&inst->fields[j].v.tname_buf);
		if (g != NULL) {
			brand_fields_release(g);
			str_release(&g->name);
			free(g->fields);
			free(g);
		}
	}
}

static void emit_branded(struct node *n, Brand_ptr brand, const char *name) {
	struct str up_hdr, up_src, hdr, src;
	int outer;

	if (n == NULL || name == NULL || name[0] == 0)
		return;
	if (brand_emitted(name))
		return;
	brand_mark(name);
	if (n->n.which != Node__interface &&
	    (n->n.which != Node__struct || n->n._struct.isGroup))
		return;

	/* A brand nested in this one is written out first, outside this
	 * guard, so its names are never mapped to this brand's file. */
	outer = g_brand_hdr == NULL;
	up_hdr = HDR;
	up_src = SRC;
	if (outer) {
		g_brand_hdr = &up_hdr;
		g_brand_src = &up_src;
	}
	HDR = (struct str) STR_INIT;
	SRC = (struct str) STR_INIT;
	emit_branded_body(n, brand, name);
	hdr = HDR;
	src = SRC;
	HDR = up_hdr;
	SRC = up_src;
	if (outer)
		g_brand_hdr = g_brand_src = NULL;

	{
		struct str *oh = outer ? &HDR : g_brand_hdr;
		struct str *os = outer ? &SRC : g_brand_src;
		str_addf(oh, "\n#ifndef CAPNP_C_BRAND_%s\n", name);
		str_addf(oh, "#define CAPNP_C_BRAND_%s 0x%" PRIx64 "\n",
		         name, g_brand_file_id);
		brand_name_macros(oh, &src);
		str_add(oh, hdr.str, hdr.len);
		str_addf(oh, "#endif\n");
		if (src.len > 0) {
			str_addf(os, "\n#if CAPNP_C_BRAND_%s == 0x%" PRIx64 "\n",
			         name, g_brand_file_id);
			str_add(os, src.str, src.len);
			str_addf(os, "#endif\n");
		}
	}
	str_release(&hdr);
	str_release(&src);
}

static void emit_branded_body(struct node *n, Brand_ptr brand, const char *name) {
	int saved, flen;
	struct node inst;
	struct str nm = STR_INIT;

	if (n->n.which == Node__interface) {
		str_addf(&HDR, "typedef struct {capn_ptr p;} %s_ptr;\n", name);
		str_addf(&HDR, "typedef struct {capn_ptr p;} %s_list;\n", name);
		return;
	}

	str_addf(&HDR, "struct %s;\n", name);
	str_addf(&HDR, "typedef struct {capn_ptr p;} %s_ptr;\n", name);
	str_addf(&HDR, "typedef struct {capn_ptr p;} %s_list;\n", name);

	saved = push_brand(brand);
	inst = *n;
	str_add(&nm, name, -1);
	inst.name = nm;
	flen = capn_len(n->n._struct.fields);
	inst.fields = calloc(flen > 0 ? (size_t) flen : 1, sizeof(inst.fields[0]));
	if (inst.fields == NULL) {
		str_release(&nm);
		g_nsubst = saved;
		return;
	}
	brand_fields(&inst, n->name.len);
	define_struct(&inst, "", "");
	str_addf(&HDR, "%s_ptr new_%s(struct capn_segment*);\n", name, name);
	str_addf(&HDR, "%s_list new_%s_list(struct capn_segment*, int len);\n", name, name);
	str_addf(&HDR, "void read_%s(struct %s*, %s_ptr);\n", name, name, name);
	str_addf(&HDR, "void write_%s(const struct %s*, %s_ptr);\n", name, name, name);
	str_addf(&HDR, "void get_%s(struct %s*, %s_list, int i);\n", name, name, name);
	str_addf(&HDR, "void set_%s(const struct %s*, %s_list, int i);\n", name, name, name);
	if (g_codecgen) {
		mk_struct_list_encoder(&g_ctx, &inst);
		mk_struct_ptr_encoder(&g_ctx, &inst);
		mk_struct_list_decoder(&g_ctx, &inst);
		mk_struct_ptr_decoder(&g_ctx, &inst);
		mk_struct_list_free(&g_ctx, &inst);
		mk_struct_ptr_free(&g_ctx, &inst);
	}
	brand_fields_release(&inst);
	free(inst.fields);
	str_release(&nm);
	g_nsubst = saved;
}

#if 0
/* Commenting out interfaces until the RPC protocol has been spec'd */
static int find_offset(struct str *v, int inc, uint64_t mask) {
	int i, j;
	union {uint64_t u; char c[8];} umask;
	umask.u = capn_flip64(mask);
	for (i = 0; i < v->len*8; i += inc) {
		for (j = i; j < i+inc; j++) {
			if (((uint8_t*)v->str)[j/8] & (1 << (j%8))) {
				goto loop;
			}
		}

		for (j = i; j < i+inc; j++) {
			((uint8_t*)v->str)[j/8] |= 1 << (j%8);
		}

		return j/inc;
loop:
		continue;
	}
	str_add(v, umask.c, 8);
	return (v->len-8)/inc;
}

static void define_method(struct node *iface, int ord) {
	static struct str buf = STR_INIT;
	struct member *mbrs;
	struct InterfaceNode_Method method;
	int i, ptrs = 0, datasz;

	get_InterfaceNode_Method(&method, iface->i.methods, ord);
	mbrs = calloc(method.params.p.len, sizeof(*mbrs));

	str_reset(&buf);

	for (i = 0; i < method.params.p.len; i++) {
		struct InterfaceNode_Method_Param param;
		struct member *m = &mbrs[i];

		get_InterfaceNode_Method_Param(&param, method.params, i);
		decode_value(&m->v, param.type, param.defaultValue, NULL);
		m->m.name = param.name;
		m->m.annotations = param.annotations;
		m->m.ordinal = i;

		switch (m->v.t.body_tag) {
		case Type__void:
			break;
		case Type__bool:
			m->f.offset = find_offset(&buf, 1, 1);
			break;
		case Type_int8:
		case Type_uint8:
			m->f.offset = find_offset(&buf, 8, 0xFF);
			break;
		case Type_int16:
		case Type_uint16:
		case Type__enum:
			m->f.offset = find_offset(&buf, 16, 0xFFFF);
			break;
		case Type_int32:
		case Type_uint32:
		case Type_float32:
			m->f.offset = find_offset(&buf, 32, 0xFFFFFFFFu);
			break;
		case Type_int64:
		case Type_uint64:
		case Type_float64:
			m->f.offset = find_offset(&buf, 64, ~((uint64_t) 0));
			break;
		case Type_text:
		case Type_data:
		case Type__list:
		case Type__struct:
		case Type__interface:
		case Type_anyPointer:
			m->f.offset = ptrs++;
			break;
		}
	}

	datasz = buf.len;


	/* write function to initiate a call */

	str_addf(&HDR, "\nint write_%s_%s(struct capn_msg*", iface->name.str, method.name.str);
	str_addf(&SRC, "\nint write_%s_%s(struct capn_msg *m", iface->name.str, method.name.str);
	for (i = 0; i < method.params.p.len; i++) {
		struct member *m = &mbrs[i];
		str_addf(&HDR, ", %s %s", m->v.tname, m->m.name.str);
		str_addf(&SRC, ", %s a%d", m->v.tname, i);
	}
	str_addf(&HDR, ");\n");
	str_addf(&SRC, ") {\n");

	str_addf(&SRC, "\tint err = 0;\n");
	str_addf(&SRC, "\tm->method = %d;\n", ord);
	str_addf(&SRC, "\tm->iface = ((uint64_t) %#xu << 32) | %#xu;\n", (uint32_t) (iface->n.id >> 32), (uint32_t) iface->n.id);

	if (datasz || ptrs) {
		str_addf(&SRC, "\tm->args = capn_new_struct(m->seg, %d, %d);\n", datasz, ptrs);
	} else {
		g_nullused = 1;
		str_addf(&SRC, "\tm->args = capn_null;\n");
	}

	for (i = 0; i < method.params.p.len; i++) {
		set_member(&mbrs[i], "m->args", "\t", strf(&buf, "a%d", i));
	}

	str_addf(&SRC, "\treturn err;\n");
	str_addf(&SRC, "}\n");


	/* read function to handle a call */

	if (datasz || ptrs) {
		str_addf(&HDR, "void read_%s_%s(struct capn_msg*", iface->name.str, method.name.str);
		str_addf(&SRC, "void read_%s_%s(struct capn_msg *m", iface->name.str, method.name.str);
		for (i = 0; i < method.params.p.len; i++) {
			struct member *m = &mbrs[i];
			str_addf(&HDR, ", %s *%s", m->v.tname, m->m.name.str);
			str_addf(&SRC, ", %s *a%d", m->v.tname, i);
		}
		str_addf(&HDR, ");\n");
		str_addf(&SRC, ") {\n");

		for (i = 0; i < method.params.p.len; i++) {
			get_member(&mbrs[i], "m->args", "\t", strf(&buf, "*a%d", i));
		}

		str_addf(&SRC, "}\n");
	}

	free(mbrs);
}
#endif

static void declare_interfaces(struct node *file_node) {
	struct node *n;
	int any = 0;

	for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
		if (n->n.which != Node__interface)
			continue;
		if (!any) {
			str_addf(&HDR, "\n");
			any = 1;
		}
		str_addf(&HDR, "typedef struct {capn_ptr p;} %s_ptr;\n", n->name.str);
		str_addf(&HDR, "typedef struct {capn_ptr p;} %s_list;\n", n->name.str);
	}
}

/* Emit the interface id and one descriptor per method.
 *
 * A caller needs three things the schema already knows: which interface,
 * which ordinal, and how big the parameter struct is. Spelling those at
 * the call site is how an argument goes missing -- a parameter struct one
 * word too small drops any field past the end without complaint -- so
 * they are emitted here instead.
 */
static void define_interface_methods(struct node *n)
{
	int i, count;

	str_addf(&HDR, "\n/* Interface %s: id and method descriptors. */\n",
		 n->name.str);
	str_addf(&HDR, "#define %s_INTERFACE_ID 0x%016" PRIx64 "ULL\n",
		 n->name.str, n->n.id);

	count = capn_len(n->n._interface.methods);
	if (count == 0)
		return;

	str_addf(&HDR, "struct %s_method {\n", n->name.str);
	str_addf(&HDR, "\tuint16_t ordinal;\n");
	str_addf(&HDR, "\tint params_datasz;   /* bytes */\n");
	str_addf(&HDR, "\tint params_ptrs;\n");
	str_addf(&HDR, "\tint results_datasz;\n");
	str_addf(&HDR, "\tint results_ptrs;\n");
	str_addf(&HDR, "};\n");

	for (i = 0; i < count; i++) {
		struct Method m;
		struct node *pn, *rn;
		int pdw = 0, ppw = 0, rdw = 0, rpw = 0;

		get_Method(&m, n->n._interface.methods, i);
		pn = find_node_mayfail(m.paramStructType);
		rn = find_node_mayfail(m.resultStructType);
		if (pn && pn->n.which == Node__struct) {
			pdw = pn->n._struct.dataWordCount * 8;
			ppw = pn->n._struct.pointerCount;
		}
		if (rn && rn->n.which == Node__struct) {
			rdw = rn->n._struct.dataWordCount * 8;
			rpw = rn->n._struct.pointerCount;
		}
		str_addf(&HDR,
			 "static const struct %s_method %s_%.*s_method = "
			 "{%d, %d, %d, %d, %d};\n",
			 n->name.str, n->name.str, m.name.len, m.name.str,
			 i, pdw, ppw, rdw, rpw);
	}
}

/* Emit `interface_id == X` for `iface` and every interface it extends.
 * capnpc-c++ dispatchCall switches on each transitive superclass id and
 * runs that interface's own methods. The handlers here live on the
 * server object behind the direct superclass pointer, so that
 * superclass's dispatch receives the ancestor id. */
static void emit_ancestor_id_tests(struct node *iface, int *first, int depth)
{
	int i;

	if (iface == NULL || iface->n.which != Node__interface || depth > 64)
		return;
	if (!*first)
		str_addf(&SRC, " || ");
	*first = 0;
	str_addf(&SRC, "interface_id == %s_INTERFACE_ID", iface->name.str);
	for (i = 0; i < capn_len(iface->n._interface.superclasses); i++) {
		struct Superclass superclass;
		struct node *older;

		get_Superclass(&superclass, iface->n._interface.superclasses, i);
		older = find_node_mayfail(superclass.id);
		emit_ancestor_id_tests(older, first, depth + 1);
	}
}

/* Largest result a method of `iface` or any interface it extends will
 * write. A subclass connection sizes its results from the subclass
 * macros, and an inherited method writes into that same struct. */
static void consider_result_bounds(struct node *iface, int *maxd, int *maxp, int depth)
{
	int i;

	if (iface == NULL || iface->n.which != Node__interface || depth > 64)
		return;
	for (i = 0; i < capn_len(iface->n._interface.methods); i++) {
		struct Method m;
		struct node *rn;

		get_Method(&m, iface->n._interface.methods, i);
		rn = find_node_mayfail(m.resultStructType);
		if (rn == NULL || !rn->rpc_struct)
			continue;
		if ((int) rn->n._struct.dataWordCount * 8 > *maxd)
			*maxd = (int) rn->n._struct.dataWordCount * 8;
		if ((int) rn->n._struct.pointerCount > *maxp)
			*maxp = (int) rn->n._struct.pointerCount;
	}
	for (i = 0; i < capn_len(iface->n._interface.superclasses); i++) {
		struct Superclass superclass;
		struct node *parent;

		get_Superclass(&superclass, iface->n._interface.superclasses, i);
		parent = find_node_mayfail(superclass.id);
		consider_result_bounds(parent, maxd, maxp, depth + 1);
	}
}

static int interface_has_superclass(struct node *n)
{
	int i;

	for (i = 0; i < capn_len(n->n._interface.superclasses); i++) {
		struct Superclass superclass;
		struct node *parent;

		get_Superclass(&superclass, n->n._interface.superclasses, i);
		parent = find_node_mayfail(superclass.id);
		if (parent && parent->n.which == Node__interface)
			return 1;
	}
	return 0;
}

/* Typed RPC stubs ($C.rpcstubs): for each method a client call helper, a
 * reader for its results, and a slot in a server vtable that
 * <Interface>_dispatch routes to. */
static void define_rpcstubs(struct node *n)
{
	int i, count = capn_len(n->n._interface.methods);
	const char *I = n->name.str;
	int maxd = 0, maxp = 0;

	/* An interface that only inherits still needs a dispatcher and result
	 * sizes. A further subclass forwards a grandparent id to it, and a
	 * connection sized from this interface serves those inherited methods. */
	if (count == 0 && !interface_has_superclass(n))
		return;
	consider_result_bounds(n, &maxd, &maxp, 0);

	/* A `-> stream` method answers with the library's StreamResult, which
	 * has no struct here: its handler takes no results and its stub has no
	 * result reader. */
	str_addf(&HDR, "\n/* RPC stubs for %s. */\n", I);
	str_addf(&HDR, "struct %s_server {\n\tvoid *self;\n", I);
	for (i = 0; i < capn_len(n->n._interface.superclasses); i++) {
		struct Superclass superclass;
		struct node *parent;

		get_Superclass(&superclass, n->n._interface.superclasses, i);
		parent = find_node_mayfail(superclass.id);
		if (parent && parent->n.which == Node__interface)
			str_addf(&HDR, "\tconst struct %s_server *super_%s;\n",
				 parent->name.str, parent->name.str);
	}
	for (i = 0; i < count; i++) {
		struct Method m;
		struct node *pn, *rn;
		get_Method(&m, n->n._interface.methods, i);
		pn = find_node_mayfail(m.paramStructType);
		rn = find_node_mayfail(m.resultStructType);
		if (!pn || !pn->rpc_struct)
			continue;
		if (rn && rn->rpc_struct) {
			str_addf(&HDR, "\tint (*on_%.*s)(void *self, const struct %s *in, struct %s *out, %s_ptr results);\n",
					m.name.len, m.name.str, pn->name.str, rn->name.str, rn->name.str);
		} else {
			str_addf(&HDR, "\tint (*on_%.*s)(void *self, const struct %s *in, capn_ptr results);\n",
					m.name.len, m.name.str, pn->name.str);
		}
	}
	str_addf(&HDR, "};\n");
	str_addf(&HDR, "/* Pass these to capn_rpc_set_result_size so results fit. */\n"
			"#define %s_RESULT_DATASZ %d\n#define %s_RESULT_PTRS %d\n", I, maxd, I, maxp);
	str_addf(&HDR, "int %s_dispatch(void *server, uint64_t interface_id, uint16_t method_id, capn_ptr params, capn_ptr results);\n", I);

	str_addf(&SRC, "\nint %s_dispatch(void *server, uint64_t interface_id, uint16_t method_id, capn_ptr params, capn_ptr results) {\n", I);
	str_addf(&SRC, "\tconst struct %s_server *srv = (const struct %s_server *) server;\n", I, I);
	str_addf(&SRC, "\tcapnp_use(srv);\n\tcapnp_use(results);\n");
	str_addf(&SRC, "\tif (interface_id != %s_INTERFACE_ID) {\n", I);
	for (i = 0; i < capn_len(n->n._interface.superclasses); i++) {
		struct Superclass superclass;
		struct node *parent;
		int first = 1;

		get_Superclass(&superclass, n->n._interface.superclasses, i);
		parent = find_node_mayfail(superclass.id);
		if (!parent || parent->n.which != Node__interface)
			continue;
		str_addf(&SRC, "\t\tif (srv->super_%s != NULL && (", parent->name.str);
		emit_ancestor_id_tests(parent, &first, 0);
		str_addf(&SRC,
			 "))\n\t\t\treturn %s_dispatch((void *) srv->super_%s, interface_id, method_id, params, results);\n",
			 parent->name.str, parent->name.str);
	}
	str_addf(&SRC, "\t\treturn -1;\n\t}\n\tswitch (method_id) {\n");

	for (i = 0; i < count; i++) {
		struct Method m;
		struct node *pn, *rn;
		int has_results;
		get_Method(&m, n->n._interface.methods, i);
		pn = find_node_mayfail(m.paramStructType);
		rn = find_node_mayfail(m.resultStructType);
		if (!pn || !pn->rpc_struct)
			continue;
		has_results = rn && rn->rpc_struct;

		str_addf(&HDR, "uint32_t %s_call_%.*s(struct capn_rpc_conn *c, uint32_t cap, const struct %s *in);\n",
				I, m.name.len, m.name.str, pn->name.str);
		if (has_results) {
			str_addf(&HDR, "int %s_results_%.*s(struct capn_rpc_conn *c, uint32_t question, struct %s *out, struct capn *msg);\n",
					I, m.name.len, m.name.str, rn->name.str);
			str_addf(&HDR, "int %s_return_%.*s(struct capn_rpc_conn *c, uint32_t question, uint32_t generation, const struct %s *out);\n",
					I, m.name.len, m.name.str, rn->name.str);
		} else {
			str_addf(&HDR, "int %s_return_%.*s(struct capn_rpc_conn *c, uint32_t question, uint32_t generation);\n",
					I, m.name.len, m.name.str);
		}

		str_addf(&SRC, "\tcase %d: {\n\t\tstruct %s in;\n\t\t%s_ptr pp;\n\t\tint rc;\n", i, pn->name.str, pn->name.str);
		if (has_results)
			str_addf(&SRC, "\t\tstruct %s out;\n\t\t%s_ptr rp;\n", rn->name.str, rn->name.str);
		str_addf(&SRC, "\t\tif (srv->on_%.*s == NULL)\n\t\t\treturn -1;\n", m.name.len, m.name.str);
		str_addf(&SRC, "\t\tmemset(&in, 0, sizeof in);\n");
		if (has_results)
			str_addf(&SRC, "\t\tmemset(&out, 0, sizeof out);\n");
		str_addf(&SRC, "\t\tpp.p = params;\n\t\tread_%s(&in, pp);\n", pn->name.str);
		if (has_results) {
			str_addf(&SRC, "\t\trp.p = results;\n");
			str_addf(&SRC, "\t\trc = srv->on_%.*s(srv->self, &in, &out, rp);\n",
					m.name.len, m.name.str);
			str_addf(&SRC, "\t\tif (rc == CAPN_RPC_PENDING)\n\t\t\treturn CAPN_RPC_PENDING;\n");
			str_addf(&SRC, "\t\tif (rc != 0)\n\t\t\treturn rc;\n");
			str_addf(&SRC, "\t\twrite_%s(&out, rp);\n\t\treturn 0;\n\t}\n", rn->name.str);
		} else {
			str_addf(&SRC, "\t\trc = srv->on_%.*s(srv->self, &in, results);\n",
					m.name.len, m.name.str);
			str_addf(&SRC, "\t\tif (rc == CAPN_RPC_PENDING)\n\t\t\treturn CAPN_RPC_PENDING;\n");
			str_addf(&SRC, "\t\tif (rc != 0)\n\t\t\treturn rc;\n\t\treturn 0;\n\t}\n");
		}
	}
	str_addf(&SRC, "\tdefault:\n\t\treturn -1;\n\t}\n}\n");

	for (i = 0; i < count; i++) {
		struct Method m;
		struct node *pn, *rn;
		get_Method(&m, n->n._interface.methods, i);
		pn = find_node_mayfail(m.paramStructType);
		rn = find_node_mayfail(m.resultStructType);
		if (!pn || !pn->rpc_struct)
			continue;
		str_addf(&SRC, "\nstatic void %s_%.*s_fill(void *ctx, capn_ptr params) {\n\t%s_ptr pp;\n\tpp.p = params;\n\twrite_%s((const struct %s *) ctx, pp);\n}\n",
				I, m.name.len, m.name.str, pn->name.str, pn->name.str, pn->name.str);
		str_addf(&SRC, "uint32_t %s_call_%.*s(struct capn_rpc_conn *c, uint32_t cap, const struct %s *in) {\n",
				I, m.name.len, m.name.str, pn->name.str);
		/* params_datasz is the data section only. struct_bytes_count
		 * also counts the pointer section and would shift it. */
		str_addf(&SRC, "\treturn capn_rpc_send_call(c, cap, %s_INTERFACE_ID, %d, (int) (%s_word_count * 8), (int) %s_pointer_count, %s_%.*s_fill, (void *) in);\n}\n",
				I, i, pn->name.str, pn->name.str, I, m.name.len, m.name.str);
		if (rn && rn->rpc_struct) {
			str_addf(&SRC, "int %s_results_%.*s(struct capn_rpc_conn *c, uint32_t question, struct %s *out, struct capn *msg) {\n",
					I, m.name.len, m.name.str, rn->name.str);
			str_addf(&SRC, "\tcapn_ptr content;\n\t%s_ptr rp;\n\tif (capn_rpc_answer_content(c, question, msg, &content) != 0)\n\t\treturn -1;\n",
					rn->name.str);
			str_addf(&SRC, "\trp.p = content;\n\tread_%s(out, rp);\n\treturn 0;\n}\n", rn->name.str);
			/* The handler can return CAPN_RPC_PENDING and fill the
			 * results later. The struct was allocated at dispatch. */
			str_addf(&SRC, "int %s_return_%.*s(struct capn_rpc_conn *c, uint32_t question, uint32_t generation, const struct %s *out) {\n",
					I, m.name.len, m.name.str, rn->name.str);
			str_addf(&SRC, "\tcapn_ptr results;\n\t%s_ptr rp;\n\tif (out == NULL)\n\t\treturn -1;\n",
					rn->name.str);
			str_addf(&SRC, "\tresults = capn_rpc_pending_results(c, question, generation);\n"
					"\tif (results.type == CAPN_NULL)\n\t\treturn -1;\n"
					"\trp.p = results;\n\twrite_%s(out, rp);\n"
					"\treturn capn_rpc_return(c, question, generation);\n}\n",
					rn->name.str);
		} else {
			str_addf(&SRC, "int %s_return_%.*s(struct capn_rpc_conn *c, uint32_t question, uint32_t generation) {\n"
					"\treturn capn_rpc_return(c, question, generation);\n}\n",
					I, m.name.len, m.name.str);
		}
	}
}

static void define_interface(struct node *n, const char *extattr, const char *extattr_space) {
	/* Capability pointer: no struct body. List(Interface) is a pointer list. */
	str_addf(&SRC, "\n%s%s%s_ptr new_%s(struct capn_segment *s) {\n",
		 extattr, extattr_space, n->name.str, n->name.str);
	str_addf(&SRC, "\t%s_ptr p;\n", n->name.str);
	str_addf(&SRC, "\tp.p = capn_new_interface(s, 0, 0);\n");
	str_addf(&SRC, "\treturn p;\n");
	str_addf(&SRC, "}\n");

	str_addf(&SRC, "%s%s%s_list new_%s_list(struct capn_segment *s, int len) {\n",
		 extattr, extattr_space, n->name.str, n->name.str);
	str_addf(&SRC, "\t%s_list p;\n", n->name.str);
	str_addf(&SRC, "\tp.p = capn_new_ptr_list(s, len);\n");
	str_addf(&SRC, "\treturn p;\n");
	str_addf(&SRC, "}\n");

	define_interface_methods(n);
	if (g_rpcstubs)
		define_rpcstubs(n);
}

static void declare_interface_news(struct node *file_node,
		const char *extattr, const char *extattr_space) {
	struct node *n;
	int any = 0;

	for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
		if (n->n.which != Node__interface)
			continue;
		if (!any) {
			str_addf(&HDR, "\n");
			any = 1;
		}
		str_addf(&HDR, "%s%s%s_ptr new_%s(struct capn_segment*);\n",
			 extattr, extattr_space, n->name.str, n->name.str);
		str_addf(&HDR, "%s%s%s_list new_%s_list(struct capn_segment*, int len);\n",
			 extattr, extattr_space, n->name.str, n->name.str);
	}
}

static void declare(struct node *file_node, const char *format, int num) {
	struct node *n;
	str_addf(&HDR, "\n");
	for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
		if (n->n.which == Node__struct && !n->n._struct.isGroup) {
			switch (num) {
			case 3:
				str_addf(&HDR, format, n->name.str, n->name.str, n->name.str);
				break;
			case 2:
				str_addf(&HDR, format, n->name.str, n->name.str);
				break;
			case 1:
				str_addf(&HDR, format, n->name.str);
				break;
			}
		}
	}
}

static void declare_ext(struct node *file_node, const char *format, int num,
		const char *extattr, const char *extattr_space) {
	struct node *n;
	str_addf(&HDR, "\n");
	for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
		if (n->n.which == Node__struct && !n->n._struct.isGroup) {
			switch (num) {
			case 3:
				str_addf(&HDR, format, extattr, extattr_space,
					n->name.str, n->name.str, n->name.str);
				break;
			case 2:
				str_addf(&HDR, format, extattr, extattr_space,
					n->name.str, n->name.str);
				break;
			case 1:
				str_addf(&HDR, format, extattr, extattr_space,
					n->name.str);
				break;
			}
		}
	}
}

#define ANNOTATION_NAMESPACE	0xf2c035025fec7c2bUL

int main() {
	struct capn capn;
	CodeGeneratorRequest_ptr root;
	struct CodeGeneratorRequest req;
	struct node *file_node, *n, *f;
	struct node *all_files = NULL, *all_structs = NULL;
	struct id_bst *used_import_ids = NULL;
	int i, j;
	uint64_t total_len=0;
	struct capn_segment *current_seg;

	bind_codec_ctx();

#ifdef _WIN32
    /* schemas need to be read in binary mode, not default text mode */
	if(_setmode(_fileno( stdin ), _O_BINARY)==-1) {
		fprintf(stderr, "failed to set stdin to binary mode\n");
		return -1;
	}
#endif

	if (capn_init_fp(&capn, stdin, 0)==-1) {
		fprintf(stderr, "failed to read schema from stdin\n");
		return -1;
	}

	current_seg = capn.seglist;
	do{
		total_len+=current_seg->len;
		current_seg = current_seg->next;
	}while(current_seg);

	g_valseg.data = calloc(1, total_len);
	g_valseg.cap = total_len;

	root.p = capn_getp(capn_root(&capn), 0, 1);
	read_CodeGeneratorRequest(&req, root);
	schema_must_read(root.p);
	if (root.p.type == CAPN_NULL) {
		fprintf(stderr, "schema read failed\n");
		return 1;
	}

	for (i = 0; i < capn_len(req.nodes); i++) {
		n = calloc(1, sizeof(*n));
		get_Node(&n->n, req.nodes, i);
		insert_node(n);

		switch (n->n.which) {
		case Node_file:
			n->next = all_files;
			all_files = n;
			break;

		case Node__struct:
			n->next = all_structs;
			all_structs = n;
			break;

		default:
			break;
		}
	}

	for (n = all_structs; n != NULL; n = n->next) {
		n->fields = calloc(capn_len(n->n._struct.fields), sizeof(n->fields[0]));
		for (j = 0; j < capn_len(n->n._struct.fields); j++) {
			decode_field(n->fields, n->n._struct.fields, j);
		}
	}
	for (n = all_structs; n != NULL; n = n->next)
		validate_struct(n);
	grow_group_scopes(all_structs);

	for (n = all_files; n != NULL; n = n->next) {
		struct str b = STR_INIT;
		const char *namespace = NULL;

		/* apply name space if present */
		for (j = capn_len(n->n.annotations)-1; j >= 0; j--) {
			struct Annotation a;
			struct Value v;
			get_Annotation(&a, n->n.annotations, j);
			read_Value(&v, a.value);

			if (a.id == ANNOTATION_NAMESPACE) {
				if (v.which != Value_text) {
					fprintf(stderr, "%s: schema breakage on $C::namespace annotation\n",
						n->n.displayName.str);
					exit(2);
				}
				if (namespace) {
					fprintf(stderr, "%s: $C::namespace annotation appears more than once.\n",
						n->n.displayName.str);
					exit(2);
				}
				namespace = v.text.str ? v.text.str : "";
			}
		}

		if (!namespace)
			namespace = "";

		for (i = capn_len(n->n.nestedNodes)-1; i >= 0; i--) {
			struct Node_NestedNode nest;
			get_Node_NestedNode(&nest, n->n.nestedNodes, i);
			struct node *nn = find_node_mayfail(nest.id);
			if (nn) {
				resolve_names(&b, nn, nest.name, n, namespace);
			}
		}

		str_release(&b);
	}

	/* find all the used imports */
	for (n = all_structs; n != NULL; n = n->next) {
		char *display_name = strdup(n->n.displayName.str);
		char *file_name = strtok(display_name, ":");

		if (!file_name) {
			fprintf(stderr, "Unable to determine file name for struct node: %s\n",
				n->n.displayName.str);
			exit(2);
		}

		/* find the file node corresponding to the file name */
		for (f = all_files; f != NULL; f = f->next) {
			if (!strcmp(file_name, f->n.displayName.str))
				break;
		}

		if (!f) {
			fprintf(stderr, "Unable to find file node with file name: %s\n", file_name);
			exit(2);
		}

		/* mark this import as used */
		if (!contains_id(used_import_ids, f->n.id))
			used_import_ids = insert_id(used_import_ids, f->n.id);

		free(display_name);
	}

	json_dup_walk(all_files);

	for (i = 0; i < capn_len(req.requestedFiles); i++) {
		struct CodeGeneratorRequest_RequestedFile file_req;
		static struct str b = STR_INIT;
		char *p;
		const char *nameinfix = NULL;
		FILE *srcf, *hdrf;
		const char *unused;
		struct id_bst * donotinclude_ids = NULL;
		struct string_list * extraheader_strings = NULL;
		const char *extattr = NULL;
		const char *extattr_space = "";

		g_valc = 0;
		g_valseg.len = 0;
		g_val0used = 0;
		g_nullused = 0;
		g_textnullused = 0;
		g_codecgen = 0;
		g_reflect = 0;
		g_rpcstubs = 0;
		capn_init_malloc(&g_valcapn);
		capn_append_segment(&g_valcapn, &g_valseg);

		get_CodeGeneratorRequest_RequestedFile(&file_req, req.requestedFiles, i);
		file_node = find_node(file_req.id);
		if (file_node == NULL) {
			fprintf(stderr, "invalid file_node specified\n");
			exit(2);
		}

		for (j = capn_len(file_node->n.annotations)-1; j >= 0; j--) {
			struct Annotation a;
			struct Value v;
			get_Annotation(&a, file_node->n.annotations, j);
			read_Value(&v, a.value);

			switch (a.id) {
			case 0x85a8d86d736ba637UL:	/* $C::nameinfix */
				if (v.which != Value_text) {
					fprintf(stderr, "schema breakage on $C::nameinfix annotation\n");
					exit(2);
				}
				if (nameinfix) {
					fprintf(stderr, "$C::nameinfix annotation appears more than once\n");
					exit(2);
				}
				nameinfix = v.text.str ? v.text.str : "";
				break;
			case 0xf72bc690355d66deUL:	/* $C::fieldgetset */
				g_fieldgetset = 1;
				break;
			case ANNOTATION_CODECGEN:	/* $C::codecgen */
				g_codecgen = 1;
				break;
			case ANNOTATION_REFLECT:	/* $C::reflect */
				g_reflect = 1;
				break;
			case ANNOTATION_RPCSTUBS:	/* $C::rpcstubs */
				g_rpcstubs = 1;
				break;
			case 0x8c99797357b357e9UL:	/* $C::donotinclude */
				if (v.which != Value_uint64)
				{
					fprintf(stderr, "schema breakage on $C::donotinclude annotation\n");
					exit(2);
				}
				donotinclude_ids = insert_id(donotinclude_ids, v.uint64);
				break;
			case 0xbadb496d09cf4612UL:	/* $C::extraheader("...") */
				if (v.which != Value_text)
				{
					fprintf(stderr, "schema breakage on $C::extraheader annotation\n");
					exit(2);
				}
				extraheader_strings = insert_file(extraheader_strings, v.text.str ? v.text.str : "");
				break;
			case 0xd187bca5c6844c24UL:	/* $C::extendedattribute("...") */
				if (v.which != Value_text)
				{
					fprintf(stderr, "schema breakage on $C::extendedattribute annotation\n");
					exit(2);
				}
				if (extattr) {
					fprintf(stderr, "$C::extendedattribute annotation appears more than once\n");
					exit(2);
				}
				if (v.text.str && strlen(v.text.str)) {
					extattr = v.text.str;
					extattr_space = " ";
				}
				break;
			}
		}
		if (!nameinfix)
			nameinfix = "";
		if (!extattr)
			extattr = "";

		str_reset(&HDR);
		str_reset(&SRC);
		brand_done_clear();
		g_brand_file_id = file_node->n.id;

		str_addf(&HDR, "#ifndef CAPN_%X%X\n", (uint32_t) (file_node->n.id >> 32), (uint32_t) file_node->n.id);
		str_addf(&HDR, "#define CAPN_%X%X\n", (uint32_t) (file_node->n.id >> 32), (uint32_t) file_node->n.id);
		str_addf(&HDR, "/* AUTO GENERATED - DO NOT EDIT */\n");
		str_addf(&HDR, "#include <capnp_c.h>\n");
		if (g_reflect)
			str_addf(&HDR, "#include <capn-dyn.h>\n");
		if (g_rpcstubs)
			str_addf(&HDR, "#include <capn-rpc.h>\n");
		/* Do [extraheader] in declaration order. */
		{
			struct string_list ** current = &extraheader_strings;
			struct string_list ** prev = &extraheader_strings;
			while (*current)
			{
				prev = current;
				current = &(*current)->next;
			}
			current = prev;
			while (*current)
			{
				str_addf(&HDR, "%s\n", (*current)->string);
				current = &(*current)->prev;
			}
		}
		str_addf(&HDR, "\n");
		if (g_codecgen) {
			str_addf(&HDR, "#ifndef STRING_DUP\n"
					"#define STRING_DUP strdup\n"
					"#endif\n\n");
		}
		str_addf(&HDR, "#if CAPN_VERSION != 1\n");
		str_addf(&HDR, "#error \"version mismatch between capnp_c.h and generated code\"\n");
		str_addf(&HDR, "#endif\n\n");
		str_addf(&HDR, "#ifndef capnp_nowarn\n"
				"# ifdef __GNUC__\n"
				"#  define capnp_nowarn __extension__\n"
				"# else\n"
				"#  define capnp_nowarn\n"
				"# endif\n"
				"#endif\n\n");

		for (j = 0; j < capn_len(file_req.imports); j++) {
			struct CodeGeneratorRequest_RequestedFile_Import im;
			get_CodeGeneratorRequest_RequestedFile_Import(&im, file_req.imports, j);

			// Check if this import is in the "do not include" list.
			if (contains_id(donotinclude_ids, im.id))
			{
				continue;
			}

			// Check if this import is used at all.
			if (!contains_id(used_import_ids, im.id)) {
				continue;
			}

			// capnp adds this import itself for `-> stream` methods, and
			// no generated header for it ships with the runtime.
			if (im.id == CAPNP_STREAM_FILE_ID) {
				continue;
			}

			// Ignore leading slashes when generating C file #include's.
			// This signifies an absolute import in a library directory.
			const char *base_path = im.name.str[0] == '/' ? &im.name.str[1] : im.name.str;
			str_addf(&HDR, "#include \"%s%s.h\"\n", base_path, nameinfix);
		}

		free_id_bst(donotinclude_ids);
		free_string_list(extraheader_strings);

		str_addf(&HDR, "\n#ifdef __cplusplus\nextern \"C\" {\n#endif\n");

		declare_ext(file_node, "struct %s%s%s;\n", 1, extattr, extattr_space);
		declare(file_node, "typedef struct {capn_ptr p;} %s_ptr;\n", 1);
		declare(file_node, "typedef struct {capn_ptr p;} %s_list;\n", 1);
		declare_interfaces(file_node);

		for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
			if (n->n.which == Node__enum) {
				define_enum(n);
			}
		}

		for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
			if (n->n.which == Node__const) {
				define_const(n);
			}
		}

		for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
			if (n->n.which == Node__struct && !n->n._struct.isGroup) {
				define_struct(n, extattr, extattr_space);
				if (g_codecgen) {
					mk_struct_list_encoder(&g_ctx, n);
					mk_struct_ptr_encoder(&g_ctx, n);
					mk_struct_list_decoder(&g_ctx, n);
					mk_struct_ptr_decoder(&g_ctx, n);
					mk_struct_list_free(&g_ctx, n);
					mk_struct_ptr_free(&g_ctx, n);
				}
			}
		}

		for (n = file_node->file_nodes; n != NULL; n = n->next_file_node) {
			if (n->n.which == Node__interface)
				define_interface(n, extattr, extattr_space);
		}

		declare_ext(file_node, "%s%s%s_ptr new_%s(struct capn_segment*);\n", 2, extattr, extattr_space);
		declare_ext(file_node, "%s%s%s_list new_%s_list(struct capn_segment*, int len);\n", 2, extattr, extattr_space);
		declare_interface_news(file_node, extattr, extattr_space);
		declare_ext(file_node, "%s%svoid read_%s(struct %s*, %s_ptr);\n", 3, extattr, extattr_space);
		declare_ext(file_node, "%s%svoid write_%s(const struct %s*, %s_ptr);\n", 3, extattr, extattr_space);
		declare_ext(file_node, "%s%svoid get_%s(struct %s*, %s_list, int i);\n", 3, extattr, extattr_space);
		declare_ext(file_node, "%s%svoid set_%s(const struct %s*, %s_list, int i);\n", 3, extattr, extattr_space);

		if (g_codecgen)
			declare_codec(&g_ctx, file_node);
		if (g_reflect) {
			declare_reflect(&g_ctx, file_node);
			define_reflect(&g_ctx, file_node);
		}

		str_addf(&HDR, "\n#ifdef __cplusplus\n}\n#endif\n#endif\n");

		/* write out the header */

		hdrf = fopen(strf(&b, "%s%s.h", file_node->n.displayName.str, nameinfix), "w");
		if (!hdrf) {
			fprintf(stderr, "failed to open %s: %s\n", b.str, strerror(errno));
			exit(2);
		}
		fwrite(HDR.str, 1, HDR.len, hdrf);
		fclose(hdrf);

		/* write out the source */

		srcf = fopen(strf(&b, "%s%s.c", file_node->n.displayName.str, nameinfix), "w");
		if (!srcf) {
			fprintf(stderr, "failed to open %s: %s\n", b.str, strerror(errno));
			exit(2);
		}
		p = strrchr(file_node->n.displayName.str, '/');
		fprintf(srcf, "#include \"%s%s.h\"\n", p ? p+1 : file_node->n.displayName.str, nameinfix);
		fprintf(srcf, "/* AUTO GENERATED - DO NOT EDIT */\n");
		fprintf(srcf, "#ifdef __GNUC__\n"
				"# define capnp_unused __attribute__((unused))\n"
				"# define capnp_use(x) (void) (x);\n"
				"#else\n"
				"# define capnp_unused\n"
				"# define capnp_use(x)\n"
				"#endif\n\n");

		if (g_codecgen) {
			fprintf(srcf, "#include <stdlib.h>\n"
					"#include <string.h>\n");
		} else if (g_rpcstubs) {
			fprintf(srcf, "#include <string.h>\n");
		}

		/* A brand defined by another header skips its code here, and
		 * that code can be the only user of these. */
		unused = g_brand_done != NULL ? " capnp_unused" : "";
		if (g_val0used)
			/* A named object, not a string literal: the compiler may merge
			 * equal literals across translation units, and the writer
			 * tells this placeholder from a caller's own "" by address. */
			fprintf(srcf, "static const char capn_val0_str[1] = {0};\n"
					"static const capn_text capn_val0%s = {0,capn_val0_str,0};\n", unused);
		if (g_nullused)
			fprintf(srcf, "static const capn_ptr capn_null%s = {CAPN_NULL,0,0,0,0,0,0,0,0,0,0,0};\n", unused);
		if (g_textnullused)
			fprintf(srcf, "static const capn_text capn_text_null%s = {0,0,0};\n", unused);

		if (g_valseg.len > 8) {
			size_t k;
			fprintf(srcf, "static const uint8_t capn_buf[%zu]%s = {", g_valseg.len-8, unused);
			for (k = 8; k < g_valseg.len; k++) {
				if (k > 8)
					fprintf(srcf, ",");
				if ((k % 8) == 0)
					fprintf(srcf, "\n\t");
				fprintf(srcf, "%u", ((uint8_t*)g_valseg.data)[k]);
			}
			fprintf(srcf, "\n};\n");

			fprintf(srcf, "static const struct capn_segment capn_seg%s = {{0},0,0,0,(char*)&capn_buf[0],%zu,%zu,0};\n",
					unused, g_valseg.len-8, g_valseg.len-8);
		}

		fwrite(SRC.str, 1, SRC.len, srcf);
		fclose(srcf);

		capn_free(&g_valcapn);
	}

	/* One set serves every requested file, so it outlives the loop. */
	free_id_bst(used_import_ids);
	return 0;
}
