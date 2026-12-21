#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "player.h"

/** Registers the M1 administration commands on the serial console (call before the REPL starts). */
void admin_cmds_register(void);

/** Short English name of a player result, for logs and the console. */
const char *admin_player_status_name(player_status_t status);

/** Reads one line from the USB console without echo (passwords, keys); false after 2 min. */
bool admin_read_hidden_line(char *buf, size_t size);
