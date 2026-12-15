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

#include "bot_chat.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace fntech2::bot {

namespace {

constexpr float kPerBotChatCooldown = 14.0f;
constexpr float kGlobalChatCooldown = 4.5f;

bool EqI(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (std::tolower(static_cast<unsigned char>(*a)) !=
            std::tolower(static_cast<unsigned char>(*b))) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

bool ContainsI(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    const size_t nlen = std::strlen(needle);
    for (const char *p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               std::tolower(static_cast<unsigned char>(p[i])) ==
               std::tolower(static_cast<unsigned char>(needle[i]))) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

ChatEvent EventFromName(const char *name) {
    if (EqI(name, "ENTERGAME"))     return ChatEvent::EnterGame;
    if (EqI(name, "LEVELSTART"))    return ChatEvent::LevelStart;
    if (EqI(name, "KILL"))          return ChatEvent::Kill;
    if (EqI(name, "DEATH"))         return ChatEvent::Death;
    if (EqI(name, "ORDER_ACK"))     return ChatEvent::OrderAck;
    if (EqI(name, "FLAG_CAPTURE"))  return ChatEvent::FlagCapture;
    if (EqI(name, "REPLY_GG"))      return ChatEvent::ReplyGG;
    if (EqI(name, "REPLY_NICESHOT"))return ChatEvent::ReplyNiceShot;
    if (EqI(name, "REPLY_HELP"))    return ChatEvent::ReplyHelp;
    return ChatEvent::Count;
}

} // namespace

ChatEngine::ChatEngine() {
    auto makeBank = [](const char *name) {
        ChatBankDef b{};
        b.name = name;
        return b;
    };

    /* 4 clean-room built-in standalone voices */
    {
        ChatBankDef b = makeBank("tactical");
        b.lines[static_cast<size_t>(ChatEvent::EnterGame)]     = {"Ready for deployment.", "On station.", "Comms online. Let's move."};
        b.lines[static_cast<size_t>(ChatEvent::LevelStart)]    = {"Watch the high ground.", "Control the powerups.", "Stay sharp."};
        b.lines[static_cast<size_t>(ChatEvent::Kill)]          = {"Target neutralized.", "Sector clear.", "Clean engagement."};
        b.lines[static_cast<size_t>(ChatEvent::Death)]         = {"Good angle.", "Flanked. Regrouping.", "Noted."};
        b.lines[static_cast<size_t>(ChatEvent::OrderAck)]      = {"Copy that, moving.", "Affirmative.", "En route."};
        b.lines[static_cast<size_t>(ChatEvent::FlagCapture)]   = {"Objective secured.", "Flag captured. Resetting defense."};
        b.lines[static_cast<size_t>(ChatEvent::ReplyGG)]       = {"Good match.", "Well played."};
        b.lines[static_cast<size_t>(ChatEvent::ReplyNiceShot)] = {"Appreciate it.", "Clean line."};
        b.lines[static_cast<size_t>(ChatEvent::ReplyHelp)]     = {"Moving to support.", "On my way."};
        banks_.push_back(std::move(b));
    }
    {
        ChatBankDef b = makeBank("cocky");
        b.lines[static_cast<size_t>(ChatEvent::EnterGame)]     = {"Hope you brought armor.", "Alright, let's see who wakes up first.", "Warmup's over."};
        b.lines[static_cast<size_t>(ChatEvent::LevelStart)]    = {"Dibs on the Quad.", "Try keeping up.", "Let's roll."};
        b.lines[static_cast<size_t>(ChatEvent::Kill)]          = {"Too slow.", "Walked right into that.", "Predictable."};
        b.lines[static_cast<size_t>(ChatEvent::Death)]         = {"Lucky bounce.", "Alright, that one was decent.", "Won't happen twice."};
        b.lines[static_cast<size_t>(ChatEvent::OrderAck)]      = {"Yeah yeah, heading there.", "On it."};
        b.lines[static_cast<size_t>(ChatEvent::FlagCapture)]   = {"Too easy.", "Scoreboard."};
        b.lines[static_cast<size_t>(ChatEvent::ReplyGG)]       = {"gg, rematch anytime.", "Solid game."};
        b.lines[static_cast<size_t>(ChatEvent::ReplyNiceShot)] = {"All in the wrist.", "You know it."};
        b.lines[static_cast<size_t>(ChatEvent::ReplyHelp)]     = {"Hang tight, coming.", "Got your back."};
        banks_.push_back(std::move(b));
    }
    {
        ChatBankDef b = makeBank("stoic");
        b.lines[static_cast<size_t>(ChatEvent::EnterGame)]     = {"Ready.", "Here."};
        b.lines[static_cast<size_t>(ChatEvent::LevelStart)]    = {"Begin.", "Focus."};
        b.lines[static_cast<size_t>(ChatEvent::Kill)]          = {"Done.", "Down."};
        b.lines[static_cast<size_t>(ChatEvent::Death)]         = {"Well played.", "Good shot."};
        b.lines[static_cast<size_t>(ChatEvent::OrderAck)]      = {"Acknowledged.", "Moving."};
        b.lines[static_cast<size_t>(ChatEvent::FlagCapture)]   = {"Captured.", "Point scored."};
        b.lines[static_cast<size_t>(ChatEvent::ReplyGG)]       = {"gg."};
        b.lines[static_cast<size_t>(ChatEvent::ReplyNiceShot)] = {"Thanks."};
        b.lines[static_cast<size_t>(ChatEvent::ReplyHelp)]     = {"Coming."};
        banks_.push_back(std::move(b));
    }
    {
        ChatBankDef b = makeBank("playful");
        b.lines[static_cast<size_t>(ChatEvent::EnterGame)]     = {"Hey everyone!", "GLHF!", "Time to rocket-jump."};
        b.lines[static_cast<size_t>(ChatEvent::LevelStart)]    = {"Good luck have fun!", "Race you to the railgun!"};
        b.lines[static_cast<size_t>(ChatEvent::Kill)]          = {"Boom!", "Catch!", "Gotcha!"};
        b.lines[static_cast<size_t>(ChatEvent::Death)]         = {"Oof, nice one!", "Did not see you there!", "Haha fair enough."};
        b.lines[static_cast<size_t>(ChatEvent::OrderAck)]      = {"You got it!", "Heading over now!"};
        b.lines[static_cast<size_t>(ChatEvent::FlagCapture)]   = {"Touchdown!", "Flag's home!"};
        b.lines[static_cast<size_t>(ChatEvent::ReplyGG)]       = {"gg everyone!", "Fun round!"};
        b.lines[static_cast<size_t>(ChatEvent::ReplyNiceShot)] = {"Haha thanks!", "Felt good!"};
        b.lines[static_cast<size_t>(ChatEvent::ReplyHelp)]     = {"Omw!", "Coming to help!"};
        banks_.push_back(std::move(b));
    }
}

void ChatEngine::ResetMapState() {
    for (auto &p : pending_) {
        p = {};
    }
    lastGlobalSendTime_ = -100.0f;
}

bool ChatEngine::ParseChatText(const std::string &text) {
    ChatBankDef cur{};
    ChatEvent curEv = ChatEvent::Count;
    bool inBank = false;
    bool parsedAny = false;

    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        std::string line = text.substr(pos, eol - pos);
        pos = eol + 1;

        /* Trim leading whitespace */
        size_t s = 0;
        while (s < line.size() && std::isspace(static_cast<unsigned char>(line[s]))) ++s;
        if (s >= line.size() || line[s] == '#' || (line[s] == '/' && s + 1 < line.size() && line[s + 1] == '/')) {
            continue;
        }
        line = line.substr(s);

        if (!inBank) {
            if (line.size() > 5 && EqI(line.substr(0, 4).c_str(), "bank")) {
                size_t p = 4;
                while (p < line.size() && std::isspace(static_cast<unsigned char>(line[p]))) ++p;
                size_t e = p;
                while (e < line.size() && !std::isspace(static_cast<unsigned char>(line[e])) && line[e] != '{') ++e;
                if (e > p) {
                    cur = {};
                    cur.name = line.substr(p, e - p);
                    curEv = ChatEvent::Count;
                    inBank = true;
                }
            }
        } else {
            if (line[0] == '}') {
                if (!cur.name.empty()) {
                    auto it = std::find_if(banks_.begin(), banks_.end(),
                                           [&](const ChatBankDef &d) { return EqI(d.name.c_str(), cur.name.c_str()); });
                    if (it != banks_.end()) {
                        *it = std::move(cur);
                    } else {
                        banks_.push_back(std::move(cur));
                    }
                    parsedAny = true;
                }
                inBank = false;
            } else if (line[0] == '"') {
                const size_t q2 = line.find('"', 1);
                if (q2 != std::string::npos && curEv != ChatEvent::Count && q2 > 1) {
                    cur.lines[static_cast<size_t>(curEv)].push_back(line.substr(1, q2 - 1));
                }
            } else {
                size_t e = 0;
                while (e < line.size() && !std::isspace(static_cast<unsigned char>(line[e])) && line[e] != ':') ++e;
                const ChatEvent ev = EventFromName(line.substr(0, e).c_str());
                if (ev != ChatEvent::Count) {
                    curEv = ev;
                }
            }
        }
    }
    return parsedAny;
}

void ChatEngine::LoadOptionalFromFs(const bot_world_bridge_t &bridge) {
    if (!bridge.read_fs_file || !bridge.free_fs_file) {
        return;
    }
    size_t sz = 0;
    void *buf = bridge.read_fs_file(bridge.user_data, "bots/fntech2.chat", &sz);
    if (buf) {
        if (sz > 0) {
            ParseChatText(std::string(static_cast<const char *>(buf), sz));
        }
        bridge.free_fs_file(bridge.user_data, buf);
    }
}

const ChatBankDef *ChatEngine::FindBank(const char *name) const {
    if (name && name[0]) {
        for (const ChatBankDef &b : banks_) {
            if (EqI(b.name.c_str(), name)) {
                return &b;
            }
        }
    }
    return banks_.empty() ? nullptr : &banks_[0];
}

size_t ChatEngine::PendingCount() const {
    size_t n = 0;
    for (const auto &p : pending_) {
        if (p.active) ++n;
    }
    return n;
}

bool ChatEngine::QueueEvent(BotAgent &bot,
                            ChatEvent ev,
                            bool teamOnly,
                            float now,
                            float globalDelayScale,
                            bool chatEnabled) {
    if (!chatEnabled || ev == ChatEvent::Count) {
        return false;
    }
    if ((now - bot.lastChatTime) < kPerBotChatCooldown) {
        return false;
    }

    /* Event-specific firing probability scaled by bot's chatRate */
    float baseChance = bot.traits.chatRate;
    if (ev == ChatEvent::Kill || ev == ChatEvent::Death) {
        baseChance *= 0.30f;
    } else if (ev == ChatEvent::EnterGame || ev == ChatEvent::OrderAck || ev == ChatEvent::FlagCapture) {
        baseChance = std::max(baseChance, 0.45f);
    }
    if (bot.rng.NextFloat01() > baseChance) {
        return false;
    }

    const ChatBankDef *bank = FindBank(bot.chatBank);
    if (!bank) {
        return false;
    }
    const auto &pool = bank->lines[static_cast<size_t>(ev)];
    if (pool.empty()) {
        return false;
    }

    /* Avoid duplicate pending message from same bot */
    int freeSlot = -1;
    for (size_t i = 0; i < pending_.size(); ++i) {
        if (pending_[i].active) {
            if (pending_[i].botClientNum == bot.clientNum) {
                return false;
            }
        } else if (freeSlot < 0) {
            freeSlot = static_cast<int>(i);
        }
    }
    if (freeSlot < 0) {
        return false;
    }

    const std::string &chosen = pool[bot.rng.Uniform(static_cast<uint32_t>(pool.size()))];
    const float typingDelay = (0.55f + static_cast<float>(chosen.size()) * 0.045f) *
                              Clamp(bot.traits.chatDelayScale * globalDelayScale, 0.2f, 3.0f);

    PendingChatMessage &msg = pending_[static_cast<size_t>(freeSlot)];
    msg.active = true;
    msg.botClientNum = bot.clientNum;
    msg.teamOnly = teamOnly;
    msg.deliverAtTime = now + typingDelay;
    std::snprintf(msg.text, sizeof(msg.text), "%s", chosen.c_str());

    bot.lastChatTime = now + typingDelay;
    return true;
}

void ChatEngine::OnHumanChatHeard(BotAgent *bots,
                                  size_t botCount,
                                  int32_t senderClient,
                                  bool teamOnly,
                                  const char *text,
                                  float now,
                                  float globalDelayScale,
                                  bool chatEnabled) {
    if (!chatEnabled || !bots || !text || !text[0]) {
        return;
    }

    auto containsWordI = [](const char *hay, const char *word) -> bool {
        if (!hay || !word || !*word) return false;
        const size_t wlen = std::strlen(word);
        for (const char *p = hay; *p; ++p) {
            if (p != hay && std::isalnum(static_cast<unsigned char>(p[-1]))) {
                continue;
            }
            size_t i = 0;
            while (i < wlen && p[i] &&
                   std::tolower(static_cast<unsigned char>(p[i])) ==
                       std::tolower(static_cast<unsigned char>(word[i]))) {
                ++i;
            }
            if (i == wlen && !std::isalnum(static_cast<unsigned char>(p[wlen]))) {
                return true;
            }
        }
        return false;
    };

    ChatEvent replyEv = ChatEvent::Count;
    if (containsWordI(text, "gg") || ContainsI(text, "good game")) {
        replyEv = ChatEvent::ReplyGG;
    } else if (ContainsI(text, "nice shot") || containsWordI(text, "ns")) {
        replyEv = ChatEvent::ReplyNiceShot;
    } else if (containsWordI(text, "help") || ContainsI(text, "cover me") || containsWordI(text, "follow")) {
        replyEv = ChatEvent::ReplyHelp;
    }
    if (replyEv == ChatEvent::Count) {
        return;
    }

    /* Bounded reply: at most ONE bot responds per human chat line */
    for (size_t i = 0; i < botCount; ++i) {
        if (!bots[i].active || bots[i].clientNum == senderClient) {
            continue;
        }
        if (QueueEvent(bots[i], replyEv, teamOnly, now, globalDelayScale, chatEnabled)) {
            break;
        }
    }
}

void ChatEngine::Tick(const bot_world_bridge_t &bridge, float now, bool chatEnabled) {
    if (!chatEnabled || !bridge.send_chat) {
        return;
    }
    if ((now - lastGlobalSendTime_) < kGlobalChatCooldown) {
        return;
    }

    for (auto &msg : pending_) {
        if (!msg.active || now < msg.deliverAtTime) {
            continue;
        }
        bridge.send_chat(bridge.user_data, msg.botClientNum, msg.teamOnly, msg.text);
        msg.active = false;
        lastGlobalSendTime_ = now;
        break; /* At most 1 message delivered per global throttle window */
    }
}

} // namespace fntech2::bot
