// Built-in trophies (trophies.cpp).
#pragma once
#include <vector>

struct Trophy {
    const char* id;
    const char* name;
    const char* desc;
};

const std::vector<Trophy>& trophy_list();
bool trophy_unlocked(const char* id);
int trophy_count();
void trophy_unlock(const char* id);
void trophies_tick();   // once per frame
