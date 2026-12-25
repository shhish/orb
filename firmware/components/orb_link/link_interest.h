#pragma once

#include "cJSON.h"
#include <stdbool.h>

bool link_interest_observed(void);
void link_interest_reset(void);
bool link_interest_hello(cJSON *hello);
void link_interest_accept(const cJSON *result);
bool link_interest_changed(void);
bool link_interest_report(cJSON *report);
void link_interest_sent(void);
