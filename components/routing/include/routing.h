#pragma once
#include "esp_err.h"
#include "geoip.h"
#include <stdbool.h>
#include <stdint.h>

enum { ROUTING_MAX_RULES = 256 };

typedef enum { ROUTE_PROXY, ROUTE_DIRECT } routing_action_t;
static inline const char *routing_action_name(routing_action_t action)
{
    return action == ROUTE_PROXY ? "PROXY" : "DIRECT";
}
typedef struct { char type[16], value[64], action[8]; } rule_t;
typedef struct { rule_t rules[ROUTING_MAX_RULES]; int count; char final_action[8]; } rule_list_t;

esp_err_t routing_parse(const char *text, rule_list_t *out);
bool routing_has_geoip(const rule_list_t *rules);
routing_action_t routing_eval(const rule_list_t *rules, const char *hostname, uint16_t port,
                              const geoip_db_t *db, const geoip_ip_t *ip);
