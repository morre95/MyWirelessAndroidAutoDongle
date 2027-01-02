#pragma once
#include "admin_state.h"

void serve(const Config &config, AdminState &state, SSL_CTX *ctx);
