/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#pragma once

#include "bot_state.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace fntech2::bot {

enum class ChatEvent : uint8_t {
    EnterGame = 0,
    LevelStart,
    Kill,
    Death,
    OrderAck,
    FlagCapture,
    ReplyGG,
    ReplyNiceShot,
    ReplyHelp,
    Count
};

struct ChatBankDef {
    std::string name;
    std::array<std::vector<std::string>, static_cast<size_t>(ChatEvent::Count)> lines;
};

struct PendingChatMessage {
    bool        active = false;
    int32_t     botClientNum = -1;
    bool        teamOnly = false;
    float       deliverAtTime = 0.0f;
    char        text[128]{};
};

/*
 * Separate data-driven chat bank system:
 *   - Built-in standalone clean-room banks (tactical, cocky, stoic, playful)
 *   - Optional clean-room parser for external bots/fntech2.chat
 *   - Human typing delay scaled by chatDelayScale * bot_chatDelayScale
 *   - Per-bot and global flood throttling
 *   - Bounded keyword replies to human chat
 */
class ChatEngine {
public:
    static constexpr size_t kMaxPending = 16;

    ChatEngine();

    void ResetMapState();
    void LoadOptionalFromFs(const bot_world_bridge_t &bridge);
    bool ParseChatText(const std::string &text);

    bool QueueEvent(BotAgent &bot,
                    ChatEvent ev,
                    bool teamOnly,
                    float now,
                    float globalDelayScale,
                    bool chatEnabled);

    void OnHumanChatHeard(BotAgent *bots,
                          size_t botCount,
                          int32_t senderClient,
                          bool teamOnly,
                          const char *text,
                          float now,
                          float globalDelayScale,
                          bool chatEnabled);

    /* Flush ready messages after typing delay via bridge.send_chat */
    void Tick(const bot_world_bridge_t &bridge, float now, bool chatEnabled);

    const ChatBankDef *FindBank(const char *name) const;
    size_t PendingCount() const;

private:
    std::vector<ChatBankDef> banks_;
    std::array<PendingChatMessage, kMaxPending> pending_{};
    float lastGlobalSendTime_ = -100.0f;
};

} // namespace fntech2::bot
