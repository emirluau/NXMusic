#pragma once
#include "player.hpp"

// Registers "nxmsvc" with sm and serves requests until a Shutdown command.
void runIpcServer(Player &player);
