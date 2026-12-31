#pragma once

#include <QByteArray>

namespace hakchi::games {
struct GameEntry;

struct DefaultCover {
    QByteArray mainPng;
    QByteArray smallPng;
};

// Generated only for display and transfer. A missing cover stays eligible for art searches.
DefaultCover defaultCover(const GameEntry& game);
} // namespace hakchi::games
