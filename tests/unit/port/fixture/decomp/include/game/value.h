#ifndef GAME_VALUE_H
#define GAME_VALUE_H

#include "bonus.h"

namespace game {

struct Value {
    int value() const
    {
        return v + BONUS_VALUE;
    }
    int v;
};

} // namespace game

#endif
