#include <tools/buf.h>

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct lt_buf {
    char *data;
    size_t size;
    size_t capacity;
};

static int lt_buf_grow(lt_buf_t *buf, size_t needed)
{
    char *data;
    size_t capacity;

    if (needed <= buf->capacity) {
        return 0;
    }

    capacity = buf->capacity == 0u ? 64u : buf->capacity;
    while (capacity < needed) {
        if (capacity > ((size_t)-1) / 2u) {
            return -EOVERFLOW;
        }
        capacity *= 2u;
    }

    data = (char *)realloc(buf->data, capacity);
    if (data == NULL) {
        return -ENOMEM;
    }

    buf->data = data;
    buf->capacity = capacity;
    return 0;
}

int lt_buf_new(size_t initial_capacity, lt_buf_t **out_buf)
{
    lt_buf_t *buf;
    int rc;

    if (out_buf == NULL) {
        return -EINVAL;
    }

    buf = (lt_buf_t *)calloc(1u, sizeof(*buf));
    if (buf == NULL) {
        return -ENOMEM;
    }

    rc = lt_buf_grow(buf, initial_capacity == 0u ? 1u : initial_capacity);
    if (rc != 0) {
        free(buf);
        return rc;
    }

    buf->data[0] = '\0';
    *out_buf = buf;
    return 0;
}

void lt_buf_free(lt_buf_t *buf)
{
    if (buf == NULL) {
        return;
    }

    free(buf->data);
    free(buf);
}

const char *lt_buf_data(const lt_buf_t *buf)
{
    return buf == NULL || buf->data == NULL ? "" : buf->data;
}

char *lt_buf_mutable_data(lt_buf_t *buf)
{
    return buf == NULL ? NULL : buf->data;
}

size_t lt_buf_size(const lt_buf_t *buf)
{
    return buf == NULL ? 0u : buf->size;
}

size_t lt_buf_capacity(const lt_buf_t *buf)
{
    return buf == NULL ? 0u : buf->capacity;
}

void lt_buf_clear(lt_buf_t *buf)
{
    if (buf == NULL) {
        return;
    }

    buf->size = 0u;
    if (buf->data != NULL) {
        buf->data[0] = '\0';
    }
}

int lt_buf_reserve(lt_buf_t *buf, size_t capacity)
{
    if (buf == NULL) {
        return -EINVAL;
    }

    return lt_buf_grow(buf, capacity == 0u ? 1u : capacity);
}

int lt_buf_append(lt_buf_t *buf, const void *data, size_t len)
{
    int rc;

    if (buf == NULL || (data == NULL && len > 0u)) {
        return -EINVAL;
    }
    if (len > ((size_t)-1) - buf->size - 1u) {
        return -EOVERFLOW;
    }

    rc = lt_buf_grow(buf, buf->size + len + 1u);
    if (rc != 0) {
        return rc;
    }

    if (len > 0u) {
        memcpy(buf->data + buf->size, data, len);
    }
    buf->size += len;
    buf->data[buf->size] = '\0';
    return 0;
}

int lt_buf_append_cstr(lt_buf_t *buf, const char *text)
{
    if (text == NULL) {
        text = "";
    }

    return lt_buf_append(buf, text, strlen(text));
}

int lt_buf_appendf(lt_buf_t *buf, const char *fmt, ...)
{
    va_list args;
    va_list copy;
    int needed;
    int rc;
    size_t old_size;

    if (buf == NULL || fmt == NULL) {
        return -EINVAL;
    }

    va_start(args, fmt);
    va_copy(copy, args);
    needed = vsnprintf(NULL, 0, fmt, args);
    va_end(args);
    if (needed < 0) {
        va_end(copy);
        return -EINVAL;
    }

    old_size = buf->size;
    rc = lt_buf_grow(buf, old_size + (size_t)needed + 1u);
    if (rc != 0) {
        va_end(copy);
        return rc;
    }

    (void)vsnprintf(buf->data + old_size, (size_t)needed + 1u, fmt, copy);
    va_end(copy);
    buf->size += (size_t)needed;
    return 0;
}

int lt_buf_consume(lt_buf_t *buf, size_t len)
{
    if (buf == NULL) {
        return -EINVAL;
    }
    if (len >= buf->size) {
        lt_buf_clear(buf);
        return 0;
    }

    memmove(buf->data, buf->data + len, buf->size - len);
    buf->size -= len;
    buf->data[buf->size] = '\0';
    return 0;
}
