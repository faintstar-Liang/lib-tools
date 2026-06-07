#include <tools/config.h>

#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/types.h>

typedef struct lt_config_entry {
    char *section;
    char *key;
    char *value;
} lt_config_entry_t;

struct lt_config {
    lt_config_entry_t *entries;
    size_t count;
    size_t capacity;
};

static char *lt_trim(char *text)
{
    char *end;

    while (*text != '\0' && isspace((unsigned char)*text)) {
        text++;
    }

    if (*text == '\0') {
        return text;
    }

    end = text + strlen(text) - 1u;
    while (end > text && isspace((unsigned char)*end)) {
        *end = '\0';
        end--;
    }

    return text;
}

static void lt_strip_comment(char *line)
{
    char *cursor;

    for (cursor = line; *cursor != '\0'; cursor++) {
        if (*cursor == '#' || *cursor == ';') {
            *cursor = '\0';
            return;
        }
    }
}

static int lt_config_reserve(lt_config_t *config, size_t needed)
{
    lt_config_entry_t *entries;
    size_t capacity;

    if (needed <= config->capacity) {
        return 0;
    }

    capacity = config->capacity == 0u ? 8u : config->capacity * 2u;
    while (capacity < needed) {
        capacity *= 2u;
    }

    entries = (lt_config_entry_t *)realloc(config->entries, capacity * sizeof(*entries));
    if (entries == NULL) {
        return -ENOMEM;
    }

    config->entries = entries;
    config->capacity = capacity;
    return 0;
}

static lt_config_entry_t *lt_config_find(const lt_config_t *config, const char *section, const char *key)
{
    size_t i;
    const char *wanted_section = section == NULL ? "" : section;

    if (config == NULL || key == NULL) {
        return NULL;
    }

    for (i = 0; i < config->count; i++) {
        lt_config_entry_t *entry = &config->entries[i];
        if (strcmp(entry->section, wanted_section) == 0 && strcmp(entry->key, key) == 0) {
            return entry;
        }
    }

    return NULL;
}

int lt_config_new(lt_config_t **out_config)
{
    lt_config_t *config;

    if (out_config == NULL) {
        return -EINVAL;
    }

    config = (lt_config_t *)calloc(1u, sizeof(*config));
    if (config == NULL) {
        return -ENOMEM;
    }

    *out_config = config;
    return 0;
}

void lt_config_free(lt_config_t *config)
{
    size_t i;

    if (config == NULL) {
        return;
    }

    for (i = 0; i < config->count; i++) {
        free(config->entries[i].section);
        free(config->entries[i].key);
        free(config->entries[i].value);
    }

    free(config->entries);
    free(config);
}

int lt_config_set_string(lt_config_t *config, const char *section, const char *key, const char *value)
{
    lt_config_entry_t *entry;
    char *section_copy;
    char *key_copy;
    char *value_copy;
    int rc;

    if (config == NULL || key == NULL || *key == '\0' || value == NULL) {
        return -EINVAL;
    }

    entry = lt_config_find(config, section, key);
    if (entry != NULL) {
        value_copy = lt_strdup_local(value);
        if (value_copy == NULL) {
            return -ENOMEM;
        }
        free(entry->value);
        entry->value = value_copy;
        return 0;
    }

    rc = lt_config_reserve(config, config->count + 1u);
    if (rc != 0) {
        return rc;
    }

    section_copy = lt_strdup_local(section == NULL ? "" : section);
    key_copy = lt_strdup_local(key);
    value_copy = lt_strdup_local(value);
    if (section_copy == NULL || key_copy == NULL || value_copy == NULL) {
        free(section_copy);
        free(key_copy);
        free(value_copy);
        return -ENOMEM;
    }

    entry = &config->entries[config->count++];
    entry->section = section_copy;
    entry->key = key_copy;
    entry->value = value_copy;
    return 0;
}

int lt_config_load(const char *path, lt_config_t **out_config)
{
    FILE *file;
    char *line = NULL;
    size_t line_capacity = 0u;
    ssize_t line_len;
    char *section = NULL;
    lt_config_t *config = NULL;
    int rc;

    if (path == NULL || out_config == NULL) {
        return -EINVAL;
    }

    file = fopen(path, "r");
    if (file == NULL) {
        return lt_errno_result();
    }

    rc = lt_config_new(&config);
    if (rc != 0) {
        fclose(file);
        return rc;
    }

    section = lt_strdup_local("");
    if (section == NULL) {
        fclose(file);
        lt_config_free(config);
        return -ENOMEM;
    }

    while ((line_len = getline(&line, &line_capacity, file)) >= 0) {
        char *text;
        char *equals;

        (void)line_len;
        lt_strip_comment(line);
        text = lt_trim(line);
        if (*text == '\0') {
            continue;
        }

        if (*text == '[') {
            char *end = strchr(text, ']');
            char *new_section;

            if (end == NULL) {
                rc = -EINVAL;
                break;
            }
            *end = '\0';
            new_section = lt_strdup_local(lt_trim(text + 1));
            if (new_section == NULL) {
                rc = -ENOMEM;
                break;
            }
            free(section);
            section = new_section;
            continue;
        }

        equals = strchr(text, '=');
        if (equals == NULL) {
            rc = -EINVAL;
            break;
        }

        *equals = '\0';
        rc = lt_config_set_string(config, section, lt_trim(text), lt_trim(equals + 1));
        if (rc != 0) {
            break;
        }
    }

    free(line);
    free(section);

    if (ferror(file) != 0 && rc == 0) {
        rc = -EIO;
    }

    if (fclose(file) != 0 && rc == 0) {
        rc = lt_errno_result();
    }

    if (rc != 0) {
        lt_config_free(config);
        return rc;
    }

    *out_config = config;
    return 0;
}

int lt_config_get_string(const lt_config_t *config, const char *section, const char *key, const char **out_value)
{
    lt_config_entry_t *entry;

    if (config == NULL || key == NULL || out_value == NULL) {
        return -EINVAL;
    }

    entry = lt_config_find(config, section, key);
    if (entry == NULL) {
        return -ENOENT;
    }

    *out_value = entry->value;
    return 0;
}

int lt_config_get_int(const lt_config_t *config, const char *section, const char *key, int *out_value)
{
    const char *value;
    char *end = NULL;
    long parsed;
    int rc;

    if (out_value == NULL) {
        return -EINVAL;
    }

    rc = lt_config_get_string(config, section, key, &value);
    if (rc != 0) {
        return rc;
    }

    errno = 0;
    parsed = strtol(value, &end, 10);
    if (errno != 0 || end == value || *lt_trim(end) != '\0' || parsed < INT_MIN || parsed > INT_MAX) {
        return -EINVAL;
    }

    *out_value = (int)parsed;
    return 0;
}

int lt_config_get_bool(const lt_config_t *config, const char *section, const char *key, bool *out_value)
{
    const char *value;
    int rc;

    if (out_value == NULL) {
        return -EINVAL;
    }

    rc = lt_config_get_string(config, section, key, &value);
    if (rc != 0) {
        return rc;
    }

    if (strcasecmp(value, "true") == 0 || strcasecmp(value, "yes") == 0 ||
        strcasecmp(value, "on") == 0 || strcmp(value, "1") == 0) {
        *out_value = true;
        return 0;
    }

    if (strcasecmp(value, "false") == 0 || strcasecmp(value, "no") == 0 ||
        strcasecmp(value, "off") == 0 || strcmp(value, "0") == 0) {
        *out_value = false;
        return 0;
    }

    return -EINVAL;
}
