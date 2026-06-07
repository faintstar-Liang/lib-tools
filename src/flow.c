#include <tools/flow.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

void lt_flow_table_init(lt_flow_table_t *table)
{
    if (table != NULL) {
        memset(table, 0, sizeof(*table));
    }
}

int lt_flow_key_from_packet(const lt_packet_info_t *packet, lt_flow_key_t *out_key)
{
    if (packet == NULL || out_key == NULL) {
        return -EINVAL;
    }
    memset(out_key, 0, sizeof(*out_key));
    out_key->hook = packet->hook;
    out_key->stage = packet->stage;
    out_key->l3 = packet->l3;
    out_key->l4 = packet->l4;
    out_key->src_port = packet->src_port;
    out_key->dst_port = packet->dst_port;
    out_key->ip_proto = packet->ip_proto;
    (void)snprintf(out_key->src, sizeof(out_key->src), "%s", packet->src);
    (void)snprintf(out_key->dst, sizeof(out_key->dst), "%s", packet->dst);
    return 0;
}

int lt_flow_key_string(const lt_flow_key_t *key, char *out, size_t out_size)
{
    int n;

    if (key == NULL || out == NULL || out_size == 0u) {
        return -EINVAL;
    }
    n = snprintf(out, out_size, "%s/%s/%s/%s:%u>%s:%u",
                 lt_packet_hook_name(key->hook), lt_packet_stage_name(key->stage),
                 lt_packet_l4_name(key->l4), key->src, (unsigned)key->src_port,
                 key->dst, (unsigned)key->dst_port);
    if (n < 0 || (size_t)n >= out_size) {
        return -ENOSPC;
    }
    return 0;
}

static bool lt_flow_key_equal(const lt_flow_key_t *a, const lt_flow_key_t *b)
{
    return a->hook == b->hook && a->stage == b->stage && a->l3 == b->l3 &&
           a->l4 == b->l4 && a->src_port == b->src_port && a->dst_port == b->dst_port &&
           a->ip_proto == b->ip_proto && strcmp(a->src, b->src) == 0 &&
           strcmp(a->dst, b->dst) == 0;
}

static lt_flow_t *lt_flow_table_find(lt_flow_table_t *table, const lt_flow_key_t *key)
{
    size_t i;

    for (i = 0u; i < LT_FLOW_MAX_FLOWS; i++) {
        if (table->flows[i].used && lt_flow_key_equal(&table->flows[i].key, key)) {
            return &table->flows[i];
        }
    }
    return NULL;
}

static lt_flow_t *lt_flow_table_slot(lt_flow_table_t *table)
{
    size_t i;
    size_t oldest = 0u;
    bool have_oldest = false;

    for (i = 0u; i < LT_FLOW_MAX_FLOWS; i++) {
        if (!table->flows[i].used) {
            table->flows[i].used = true;
            table->count++;
            return &table->flows[i];
        }
        if (!have_oldest || table->flows[i].last_ms < table->flows[oldest].last_ms) {
            oldest = i;
            have_oldest = true;
        }
    }
    table->dropped_flows++;
    memset(&table->flows[oldest], 0, sizeof(table->flows[oldest]));
    table->flows[oldest].used = true;
    return &table->flows[oldest];
}

int lt_flow_table_add_packet(lt_flow_table_t *table, const lt_packet_info_t *packet,
                             lt_flow_t **out_flow)
{
    lt_flow_key_t key;
    lt_flow_t *flow;
    int rc;

    if (table == NULL || packet == NULL) {
        return -EINVAL;
    }
    rc = lt_flow_key_from_packet(packet, &key);
    if (rc != 0) {
        return rc;
    }
    flow = lt_flow_table_find(table, &key);
    if (flow == NULL) {
        flow = lt_flow_table_slot(table);
        flow->key = key;
        (void)lt_flow_key_string(&flow->key, flow->key_text, sizeof(flow->key_text));
        flow->first_ms = packet->time_ms;
    }
    flow->packets++;
    flow->bytes += packet->packet_len;
    flow->tcp_flags |= packet->tcp_flags;
    flow->last_ms = packet->time_ms;
    if (out_flow != NULL) {
        *out_flow = flow;
    }
    return 0;
}

size_t lt_flow_table_expire(lt_flow_table_t *table, int64_t now_ms, int64_t idle_ms)
{
    size_t i;
    size_t expired = 0u;

    if (table == NULL || idle_ms <= 0) {
        return 0u;
    }
    for (i = 0u; i < LT_FLOW_MAX_FLOWS; i++) {
        if (table->flows[i].used && now_ms - table->flows[i].last_ms > idle_ms) {
            memset(&table->flows[i], 0, sizeof(table->flows[i]));
            if (table->count > 0u) {
                table->count--;
            }
            expired++;
        }
    }
    return expired;
}

static void lt_flow_top_add(lt_flow_top_t *out_top, size_t *count, size_t max_top,
                            const lt_flow_t *flow)
{
    size_t i;

    if (out_top == NULL || count == NULL || *count >= max_top || flow == NULL) {
        return;
    }
    i = (*count)++;
    (void)snprintf(out_top[i].key, sizeof(out_top[i].key), "%s", flow->key_text);
    out_top[i].packets = flow->packets;
    out_top[i].bytes = flow->bytes;
    while (i > 0u && out_top[i].bytes > out_top[i - 1u].bytes) {
        lt_flow_top_t tmp = out_top[i - 1u];
        out_top[i - 1u] = out_top[i];
        out_top[i] = tmp;
        i--;
    }
}

size_t lt_flow_table_top(const lt_flow_table_t *table, lt_flow_top_t *out_top, size_t max_top)
{
    size_t i;
    size_t count = 0u;
    lt_flow_top_t local[LT_FLOW_MAX_FLOWS];

    if (table == NULL || out_top == NULL || max_top == 0u) {
        return 0u;
    }
    memset(local, 0, sizeof(local));
    for (i = 0u; i < LT_FLOW_MAX_FLOWS; i++) {
        if (table->flows[i].used) {
            lt_flow_top_add(local, &count, LT_FLOW_MAX_FLOWS, &table->flows[i]);
        }
    }
    if (count > max_top) {
        count = max_top;
    }
    memcpy(out_top, local, count * sizeof(out_top[0]));
    return count;
}
