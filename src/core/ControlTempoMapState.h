/* Tempo map control command state serialization.
 * Copyright (c) 2026 Zene Studio contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <QJsonObject>

namespace lmms
{
class Song;
class TempoMap;
namespace control::tempoMapState
{
QJsonObject mapState(Song* song);
QJsonObject mapPayload(const TempoMap& map);
} // namespace control::tempoMapState
} // namespace lmms
