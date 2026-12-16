#include "src/people/person.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "yyjson.h"

[[nodiscard]] static bool copy_validated_string(
    yyjson_val *val,
    size_t min_chars,
    size_t max_chars,
    char *dst,
    size_t dst_cap,
    int *out_status
) {
    if (val == nullptr || yyjson_is_null(val)) {
        *out_status = 422;
        return false;
    }
    if (!yyjson_is_str(val)) {
        *out_status = 400;
        return false;
    }

    const char *str = yyjson_get_str(val);
    size_t len = yyjson_get_len(val);
    if (len == 0 && min_chars > 0) {
        *out_status = 422;
        return false;
    }

    size_t chars = 0;
    if (!utf8_codepoint_len(str, len, &chars)) {
        *out_status = 400;
        return false;
    }
    if (chars < min_chars || chars > max_chars || len >= dst_cap) {
        *out_status = 422;
        return false;
    }

    memcpy(dst, str, len);
    dst[len] = '\0';
    return true;
}

bool person_parse_create_json(
    const char *body,
    size_t len,
    person_input_t *out,
    int *out_http_status
) {
    if (body == nullptr || out == nullptr || out_http_status == nullptr) {
        if (out_http_status != nullptr) {
            *out_http_status = 400;
        }
        return false;
    }

    *out = (person_input_t){};
    *out_http_status = 400;

    if (len == 0) {
        return false;
    }

    // yyjson_read_opts does not mutate the buffer when YYJSON_READ_INSITU is unset.
    yyjson_read_err err = {};
    yyjson_doc *doc = yyjson_read_opts(
        (char *)(uintptr_t)body,
        len,
        YYJSON_READ_NOFLAG,
        nullptr,
        &err
    );
    if (doc == nullptr) {
        *out_http_status = 400;
        return false;
    }

    yyjson_val *root = yyjson_doc_get_root(doc);
    if (!yyjson_is_obj(root)) {
        yyjson_doc_free(doc);
        *out_http_status = 400;
        return false;
    }

    bool ok = false;
    // External JSON contract stays in Portuguese per Rinha 2023 Q3 specification.
    yyjson_val *nickname = yyjson_obj_get(root, "apelido");
    if (!copy_validated_string(
            nickname, 1, PERSON_NICKNAME_MAX_CHARS, out->nickname, sizeof(out->nickname), out_http_status
        )) {
        goto cleanup;
    }

    yyjson_val *name = yyjson_obj_get(root, "nome");
    if (!copy_validated_string(
            name, 1, PERSON_NAME_MAX_CHARS, out->name, sizeof(out->name), out_http_status
        )) {
        goto cleanup;
    }

    yyjson_val *birth_date = yyjson_obj_get(root, "nascimento");
    if (!copy_validated_string(
            birth_date,
            UTIL_ISO_DATE_LEN,
            UTIL_ISO_DATE_LEN,
            out->birth_date,
            sizeof(out->birth_date),
            out_http_status
        )) {
        goto cleanup;
    }
    if (!is_valid_date_iso(out->birth_date, UTIL_ISO_DATE_LEN)) {
        *out_http_status = 422;
        goto cleanup;
    }

    yyjson_val *stack = yyjson_obj_get(root, "stack");
    if (stack == nullptr || yyjson_is_null(stack)) {
        out->has_stack = false;
        out->stack_count = 0;
    } else if (!yyjson_is_arr(stack)) {
        *out_http_status = 400;
        goto cleanup;
    } else {
        size_t count = yyjson_arr_size(stack);
        if (count > PERSON_STACK_MAX_ITEMS) {
            *out_http_status = 422;
            goto cleanup;
        }
        out->has_stack = true;
        out->stack_count = count;

        size_t idx = 0;
        size_t max = 0;
        yyjson_val *item = nullptr;
        yyjson_arr_foreach(stack, idx, max, item) {
            if (!copy_validated_string(
                    item,
                    1,
                    PERSON_STACK_ITEM_MAX_CHARS,
                    out->stack[idx],
                    sizeof(out->stack[idx]),
                    out_http_status
                )) {
                goto cleanup;
            }
        }
    }

    ok = true;
    *out_http_status = 0;

cleanup:
    yyjson_doc_free(doc);
    return ok;
}

[[nodiscard]] static bool append_person_to_doc(
    yyjson_mut_doc *doc,
    yyjson_mut_val *obj,
    const person_view_t *view
) {
    if (!yyjson_mut_obj_add_str(doc, obj, "id", view->id)) {
        return false;
    }
    if (!yyjson_mut_obj_add_str(doc, obj, "apelido", view->nickname)) {
        return false;
    }
    if (!yyjson_mut_obj_add_str(doc, obj, "nome", view->name)) {
        return false;
    }
    if (!yyjson_mut_obj_add_str(doc, obj, "nascimento", view->birth_date)) {
        return false;
    }
    if (view->stack_json == nullptr) {
        return yyjson_mut_obj_add_null(doc, obj, "stack");
    }
    // array_to_json(stack)::text from PostgreSQL is already a valid JSON array.
    yyjson_mut_val *raw = yyjson_mut_rawn(doc, view->stack_json, strlen(view->stack_json));
    return raw != nullptr && yyjson_mut_obj_add_val(doc, obj, "stack", raw);
}

bool person_serialize_json(const person_view_t *view, buf_t *out) {
    if (view == nullptr || out == nullptr) {
        return false;
    }
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    if (doc == nullptr) {
        return false;
    }
    yyjson_mut_val *obj = yyjson_mut_obj(doc);
    if (obj == nullptr || !append_person_to_doc(doc, obj, view)) {
        yyjson_mut_doc_free(doc);
        return false;
    }
    yyjson_mut_doc_set_root(doc, obj);

    size_t out_len = 0;
    char *json_str = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &out_len);
    yyjson_mut_doc_free(doc);
    if (json_str == nullptr) {
        return false;
    }

    buf_reset(out);
    bool ok = buf_append(out, json_str, out_len);
    free(json_str);
    return ok;
}

bool person_serialize_list_json(const person_view_t *views, size_t count, buf_t *out) {
    if (out == nullptr || (count > 0 && views == nullptr)) {
        return false;
    }
    yyjson_mut_doc *doc = yyjson_mut_doc_new(nullptr);
    if (doc == nullptr) {
        return false;
    }
    yyjson_mut_val *arr = yyjson_mut_arr(doc);
    if (arr == nullptr) {
        yyjson_mut_doc_free(doc);
        return false;
    }

    for (size_t i = 0; i < count; i++) {
        yyjson_mut_val *obj = yyjson_mut_obj(doc);
        if (obj == nullptr ||
            !append_person_to_doc(doc, obj, &views[i]) ||
            !yyjson_mut_arr_append(arr, obj)) {
            yyjson_mut_doc_free(doc);
            return false;
        }
    }
    yyjson_mut_doc_set_root(doc, arr);

    size_t out_len = 0;
    char *json_str = yyjson_mut_write(doc, YYJSON_WRITE_NOFLAG, &out_len);
    yyjson_mut_doc_free(doc);
    if (json_str == nullptr) {
        return false;
    }

    buf_reset(out);
    bool ok = buf_append(out, json_str, out_len);
    free(json_str);
    return ok;
}
