#pragma once
// Lockstep between players (two to four): only commands travel. Each side runs the same simulation
// from the same start; a tick runs when every side's commands for it are known, and a command given
// now is played `delay` ticks later on all, so it has time to cross. With every turn goes the hash of
// the sender's state at a tick (Simulation::stateHash); each side compares the others' with its own,
// and the first tick they differ at is the desync.
//
// A turn T is one side's commands for tick T. Before tick 0: turns 0..delay, empty. After tick t has
// run: turn t + 1 + delay, with what was given since the last one. So tick t needs every other side's
// turn t, and a side that falls behind (a slow machine, a pause) holds the others at most `delay`
// ahead. On a tick all sides' commands are applied in the order of their player numbers.
//
// The sides are a star: side 0 hosts and has a link to each guest; a guest has one link, to the host.
// The host passes each guest's turns on to the other guests as they come. A guest that goes is the
// host's to tell: "side S is gone, its last turn was T" follows S's turns down every other link, and
// from T on no side waits for S. The host going ends the game for its guests.
//
// A link that drops is not the end at once (rejoin()): the host holds a guest's seat for some seconds and
// goes on listening on its port; the guest connects again, names its side with the word the host gave
// it at the start, and the two send each other again the turns the other may not have (a turn that comes
// twice is taken once). Meanwhile no tick runs past the turns in hand, so nothing is missed. A link that
// is silent - no turn, no ping - for eight seconds is taken as dropped. Past the wait the guest is gone
// as above (or, for a guest, the host). A side that leaves says so and is not waited for.
//
// Beside its commands a turn carries a control word (kControl...): what a side asks of the game itself -
// to pause or go on, a speed - reaching every side at the same tick as a command would. A paused game
// still takes turns (or the word to go on could never come): the caller steps the lockstep without
// running a tick.
//
// What must be the same on every side is the caller's: the level, the seed, the setup, the game
// data and mods (the first hash, of the state before tick 0, tells when they are not).
#include "dk2_game/Simulation.h"
#include "dk2_net/Socket.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace dk2::net {

inline constexpr std::uint8_t kMessageSetup = 1, kMessageTurn = 2, kMessageAccept = 3, kMessageRefuse = 4,  // the guest's answer to the setup: in, or why not
                              kMessageSave = 5,   // a saved game's file, behind a setup that names one
                              kMessageStart = 6,  // the host's word to begin: "<sides> <your side>"
                              kMessageGone = 7,   // the host's: a side has gone (Gone below)
                              kMessagePing = 8,   // nothing: the link is alive
                              kMessageRejoin = 9, kMessageRejoined = 10,  // a guest back on a new link (Rejoin), and the host's answer
                              kMessageBye = 11;   // this side leaves the game: not a drop, no one waits
// A turn's control word: a pause asked or lifted by that side; a speed (hundredths) that side sets.
inline constexpr std::uint32_t kControlPause = 1u << 0, kControlPaused = 1u << 1, kControlSpeed = 1u << 2;
inline constexpr std::uint32_t controlSpeed(double speed) { return kControlSpeed | std::uint32_t(speed * 100.0 + 0.5) << 8; }
inline constexpr double speedOf(std::uint32_t control) { return double(control >> 8) / 100.0; }
// 2: the hash is Simulation::stateHash; 3: the host names its mods and configs; 4: the guest answers;
// 5: a turn's control word, the speed in the setup; 6: a saved game; 7: up to four sides, the host's word to begin;
// 8: pings, a dropped link taken up again; 9: the delay in the host's word to begin; 10: the game's data named
inline constexpr std::uint32_t kProtocol = 10;
inline constexpr std::uint32_t kMaxSides = 4;

class Lockstep {
public:
    // `links`: the host's, one a guest in the order of their sides (1, 2, ...); a guest's, the one to the host.
    Lockstep(std::vector<std::shared_ptr<Socket>> links, std::uint32_t side, std::uint32_t sides, std::uint32_t delay)
        : links_(std::move(links)), side_(side), sides_(std::clamp<std::uint32_t>(sides, 2, kMaxSides)), delay_(std::clamp<std::uint32_t>(delay, 1, 40)) {
        last_.assign(sides_, ~0ull);
        turns_.resize(sides_);
        history_.resize(sides_);
        const Clock::time_point now = Clock::now();
        heardAt_.assign(links_.size(), now);
        sentAt_.assign(links_.size(), now);
        droppedAt_.assign(links_.size(), Clock::time_point{});
        said_.assign(links_.size(), false);
    }
    // A side that ends says so, so that it is not waited for as a dropped link is.
    ~Lockstep() {
        for (const std::shared_ptr<Socket>& link : links_)
            if (link != nullptr) {
                link->send(kMessageBye, "", 0);
                link->finish();  // (so the word is not lost to a reset: the other end still has turns on their way here)
            }
    }
    Lockstep(const Lockstep&) = delete;
    Lockstep& operator=(const Lockstep&) = delete;
    // A dropped link may be taken up again for `seconds`. The host's: `listener` goes on listening on its
    // port, `tokens` are the words it gave its guests (one a link). A guest's: where the host is, and its word.
    void rejoin(std::shared_ptr<Socket> listener, std::vector<std::uint64_t> tokens, std::string hostAddress, std::uint16_t hostPort, std::uint64_t token, double seconds) {
        listener_ = std::move(listener);
        tokens_ = std::move(tokens);
        hostAddress_ = std::move(hostAddress);
        hostPort_ = hostPort;
        token_ = token;
        holdSeconds_ = seconds;
    }
    // A side whose link has dropped and is waited for (the host: that guest's; a guest: 0, the host); ~0: none.
    std::uint32_t waitingFor() const {
        for (std::size_t link = 0; link < links_.size(); ++link)
            if (links_[link] == nullptr && droppedAt_[link] != Clock::time_point{} && !said_[link]) return side_ == 0 ? std::uint32_t(link) + 1 : 0u;
        return ~0u;
    }
    // Two sides and one link (the match tool).
    Lockstep(const std::shared_ptr<Socket>& link, bool host, std::uint32_t delay) : Lockstep(std::vector<std::shared_ptr<Socket>>{link}, host ? 0u : 1u, 2u, delay) {}

    // The start: the hash of the state before the first tick. Sends this side's first turns.
    void begin(std::uint64_t firstTick, std::uint64_t hash) {
        next_ = firstTick;
        mine_[firstTick] = hash;
        for (std::uint64_t t = firstTick; t <= firstTick + delay_; ++t) sendTurn(t, firstTick, t == firstTick ? hash : 0);  // (the hash once)
    }
    // A command of this side's player, played with the next turn that goes out.
    void submit(const game::Command& command) { collected_.push_back(command); }
    // A word for the game itself, with the next turn that goes out (a later pause or speed replaces an earlier).
    void control(std::uint32_t word) {
        if (word & kControlPause) control_ = (control_ & ~(kControlPause | kControlPaused)) | (word & (kControlPause | kControlPaused));
        if (word & kControlSpeed) control_ = (control_ & (kControlPause | kControlPaused)) | (word & ~(kControlPause | kControlPaused));
    }
    // What has arrived. False: the game over the network is over for this side (error()) - the host is
    // gone, or every guest is.
    bool pump() {
        const Clock::time_point now = Clock::now();
        const auto since = [&](Clock::time_point t) { return std::chrono::duration<double>(now - t).count(); };
        if (side_ == 0 && listener_ != nullptr) takeBack();
        for (std::size_t link = 0; link < links_.size(); ++link) {
            if (links_[link] == nullptr) {
                if (droppedAt_[link] == Clock::time_point{}) continue;  // gone for good
                if (since(droppedAt_[link]) > holdSeconds_) {  // the wait is over
                    droppedAt_[link] = Clock::time_point{};
                    if (side_ != 0) { error_ = "the host is gone"; return false; }
                    const Gone g{std::uint32_t(link) + 1, 0, heard_.count(std::uint32_t(link) + 1) ? heard_[std::uint32_t(link) + 1] : 0};
                    for (const std::shared_ptr<Socket>& other : links_)
                        if (other != nullptr) other->send(kMessageGone, &g, sizeof g);
                    leave(g.side, g.last);
                } else if (side_ != 0 && since(triedAt_) > 1.0) {  // a guest: the host again, a try a second
                    triedAt_ = now;
                    auto again = std::make_shared<Socket>();
                    std::string ignored;
                    if (again->connect(hostAddress_, hostPort_, ignored, 300)) {
                        const Rejoin r{side_, 0, token_, next_};
                        again->send(kMessageRejoin, &r, sizeof r);
                        links_[link] = std::move(again);
                        heardAt_[link] = sentAt_[link] = now;  // (droppedAt_ stays until the host has answered)
                    }
                }
                continue;
            }
            if (since(sentAt_[link]) > 1.0) {  // the link is alive, for the other end's eight seconds
                links_[link]->send(kMessagePing, "", 0);
                sentAt_[link] = now;
            }
            messages_.clear();
            bool there = links_[link]->receive(messages_);
            if (!messages_.empty()) heardAt_[link] = now;
            else if (since(heardAt_[link]) > 8.0) there = false;  // silent: dropped without a word
            bool bye = false;
            for (const Socket::Message& m : messages_) {
                if (m.kind == kMessageBye) { bye = true; continue; }
                if (m.kind == kMessageRejoined && side_ != 0 && m.bytes.size() == sizeof(std::uint64_t)) {
                    // Back on a new link: the host says the first of this side's turns it has not; they go again.
                    std::uint64_t from = 0;
                    std::memcpy(&from, m.bytes.data(), sizeof from);
                    for (auto it = history_[side_].lower_bound(from); it != history_[side_].end(); ++it) links_[link]->send(kMessageTurn, it->second.data(), it->second.size());
                    droppedAt_[link] = Clock::time_point{};
                    continue;
                }
                if (m.kind == kMessageGone && side_ != 0 && m.bytes.size() == sizeof(Gone)) {
                    Gone g;
                    std::memcpy(&g, m.bytes.data(), sizeof g);
                    leave(g.side, g.last);
                    continue;
                }
                if (m.kind != kMessageTurn) continue;
                Wire w;
                if (m.bytes.size() < sizeof w) { error_ = "a turn cannot be read"; return false; }
                std::memcpy(&w, m.bytes.data(), sizeof w);
                const std::uint32_t from = side_ == 0 ? std::uint32_t(link) + 1 : w.side;  // a guest's link names it; the host says whose it passes on
                if (m.bytes.size() != sizeof w + std::size_t(w.count) * sizeof(WireCommand) || from >= sides_ || from == side_) { error_ = "a turn cannot be read"; return false; }
                if (w.tick < next_ || turns_[from].count(w.tick) != 0 || w.tick > last_[from]) continue;  // had already (sent again after a drop), or past its last
                Turn& turn = turns_[from][w.tick];
                turn.control = w.control;
                for (std::uint32_t i = 0; i < w.count; ++i) {
                    WireCommand c;
                    std::memcpy(&c, m.bytes.data() + sizeof w + i * sizeof c, sizeof c);
                    game::Command command;
                    command.kind = game::Command::Kind(c.kind);
                    command.player = c.player;
                    command.x = c.x;
                    command.y = c.y;
                    command.room = c.room;
                    turn.commands.push_back(command);
                }
                heard_[from] = std::max(heard_[from], w.tick);
                if (w.hash != 0) theirs_.push_back({w.hashTick, w.hash});
                if (side_ == 0) {  // on to the other guests, marked as that side's (and kept, for one that drops)
                    w.side = from;
                    std::vector<std::uint8_t> bytes = m.bytes;
                    std::memcpy(bytes.data(), &w, sizeof w);
                    for (std::size_t other = 0; other < links_.size(); ++other)
                        if (other != link && links_[other] != nullptr) links_[other]->send(kMessageTurn, bytes.data(), bytes.size());
                    keep(from, w.tick, std::move(bytes));
                }
            }
            if (!there || bye) {  // dropped: held for a while (rejoin), the game waiting; then gone, above
                links_[link]->close();  // (others may hold the socket: the other end must see it closed now, not when they let go)
                links_[link].reset();
                droppedAt_[link] = now;
                triedAt_ = now;
                if (holdSeconds_ <= 0 || bye) { droppedAt_[link] = now - std::chrono::hours(1); said_[link] = true; }  // no wait (it said it leaves): gone at the next pump
            }
        }
        compare();
        if (others() == 0) { if (error_.empty()) error_ = side_ == 0 ? "the other players are gone" : "the host is gone"; return false; }
        return true;
    }
    // Whether the next tick may run: every other side's turn for it has come (or that side has gone).
    bool ready() const {
        for (std::uint32_t s = 0; s < sides_; ++s)
            if (s != side_ && next_ <= last_[s] && turns_[s].count(next_) == 0) return false;
        return true;
    }
    // The next tick's commands, every side's, into the simulation, and each side's control word for it
    // (`controls`: sides() words; a side that has gone gives 0). Call when ready(), then tick (or not: a
    // paused game) and ran().
    void play(game::Simulation& simulation, std::uint32_t* controls = nullptr) {
        std::vector<game::Command> all;
        for (std::uint32_t s = 0; s < sides_; ++s) {
            const auto it = turns_[s].find(next_);
            if (controls != nullptr) controls[s] = it != turns_[s].end() ? it->second.control : 0u;
            if (it == turns_[s].end()) continue;
            all.insert(all.end(), it->second.commands.begin(), it->second.commands.end());
            turns_[s].erase(it);
        }
        std::stable_sort(all.begin(), all.end(), [](const game::Command& a, const game::Command& b) { return a.player < b.player; });
        for (const game::Command& c : all) simulation.play(c);
    }
    // The tick has run: `hash` is the state now (0: not taken this tick). Sends the turn `delay` ahead.
    void ran(std::uint64_t hash) {
        ++next_;
        if (hash != 0) mine_[next_] = hash;
        sendTurn(next_ + delay_, hash != 0 ? next_ : 0, hash);
        compare();
    }
    std::uint64_t nextTick() const { return next_; }
    // Every command known here and not yet played: the turns in hand from the next tick on, every side's in
    // the order they would be played, then this side's not yet in a turn. (A saved game keeps them.)
    std::vector<game::Command> waiting() const {
        std::vector<game::Command> out;
        std::map<std::uint64_t, std::vector<game::Command>> byTick;
        for (std::uint32_t s = 0; s < sides_; ++s)
            for (auto it = turns_[s].lower_bound(next_); it != turns_[s].end(); ++it) byTick[it->first].insert(byTick[it->first].end(), it->second.commands.begin(), it->second.commands.end());
        for (auto& [tick, commands] : byTick) {
            std::stable_sort(commands.begin(), commands.end(), [](const game::Command& a, const game::Command& b) { return a.player < b.player; });
            out.insert(out.end(), commands.begin(), commands.end());
        }
        out.insert(out.end(), collected_.begin(), collected_.end());
        return out;
    }
    // This side's links closed without a word, as a line that fails (checks: the game must take them up again).
    void cutLinks() {
        for (const std::shared_ptr<Socket>& link : links_)
            if (link != nullptr) link->close();
    }
    // The sides whose turn for the next tick has not come, as a bit each (0: ready).
    std::uint32_t missing() const {
        std::uint32_t bits = 0;
        for (std::uint32_t s = 0; s < sides_; ++s)
            if (s != side_ && next_ <= last_[s] && turns_[s].count(next_) == 0) bits |= 1u << s;
        return bits;
    }
    std::uint32_t delay() const { return delay_; }
    std::uint32_t side() const { return side_; }
    std::uint32_t sides() const { return sides_; }
    // The sides still in the game besides this one; whether side `s` has gone.
    std::uint32_t others() const {
        std::uint32_t n = 0;
        for (std::uint32_t s = 0; s < sides_; ++s) n += s != side_ && last_[s] == ~0ull;
        return n;
    }
    bool gone(std::uint32_t s) const { return s < sides_ && last_[s] != ~0ull; }
    // A gone side's last turn: every side has played it by the tick after, and knows by then that it is gone.
    std::uint64_t lastTurn(std::uint32_t s) const { return s < sides_ ? last_[s] : ~0ull; }
    // The first tick this side's state differed from another's at; ~0: none seen.
    std::uint64_t desyncTick() const { return desync_; }
    std::uint64_t hashesCompared() const { return compared_; }
    const std::string& error() const { return error_; }

private:
    struct Wire { std::uint64_t tick, hashTick, hash; std::uint32_t count, control, side, pad; };
    struct WireCommand { std::int32_t x, y; std::uint16_t room; std::uint8_t kind, player; };
    struct Gone { std::uint32_t side, pad; std::uint64_t last; };
    struct Rejoin { std::uint32_t side, pad; std::uint64_t token, next; };  // a guest back: its side, the host's word for it, the tick it plays next
    using Clock = std::chrono::steady_clock;
    // A side's turn as it went on the wire, kept a while: sent again to one whose link dropped.
    void keep(std::uint32_t side, std::uint64_t tick, std::vector<std::uint8_t> bytes) {
        history_[side][tick] = std::move(bytes);
        while (history_[side].size() > 1024) history_[side].erase(history_[side].begin());
    }
    // The host's: one who connects during the game is a guest whose link dropped, if it says so rightly -
    // its side, the word it was given. It gets the link back, the first of its turns the host has not, and
    // every other side's turns from the tick it plays next.
    void takeBack() {
        if (std::shared_ptr<Socket> came = listener_->acceptPeer()) back_.push_back({std::move(came), Clock::now()});
        for (std::size_t i = 0; i < back_.size();) {
            std::vector<Socket::Message> got;
            const bool there = back_[i].first->receive(got, 1);
            if (got.empty() && there && std::chrono::duration<double>(Clock::now() - back_[i].second).count() < 5.0) { ++i; continue; }
            Rejoin r{};
            if (!got.empty() && got.front().kind == kMessageRejoin && got.front().bytes.size() == sizeof r) std::memcpy(&r, got.front().bytes.data(), sizeof r);
            const std::size_t link = r.side - 1;
            if (r.side != 0 && link < links_.size() && link < tokens_.size() && tokens_[link] == r.token && last_[r.side] == ~0ull) {
                links_[link] = back_[i].first;  // (a link thought alive is replaced too: the guest knows better that it dropped)
                droppedAt_[link] = Clock::time_point{};
                heardAt_[link] = sentAt_[link] = Clock::now();
                const std::uint64_t from = heard_.count(r.side) ? heard_[r.side] + 1 : 0;
                links_[link]->send(kMessageRejoined, &from, sizeof from);
                for (std::uint32_t s = 0; s < sides_; ++s)
                    if (s != r.side)
                        for (auto it = history_[s].lower_bound(r.next); it != history_[s].end(); ++it) links_[link]->send(kMessageTurn, it->second.data(), it->second.size());
            }
            back_.erase(back_.begin() + std::ptrdiff_t(i));
        }
    }
    struct Turn { std::vector<game::Command> commands; std::uint32_t control = 0; };
    void sendTurn(std::uint64_t tick, std::uint64_t hashTick, std::uint64_t hash) {
        Turn& turn = turns_[side_][tick];
        turn.commands = std::move(collected_);
        collected_.clear();
        turn.control = std::exchange(control_, 0u);
        std::vector<std::uint8_t> bytes(sizeof(Wire) + turn.commands.size() * sizeof(WireCommand));
        const Wire w{tick, hashTick, hash, std::uint32_t(turn.commands.size()), turn.control, side_, 0};
        std::memcpy(bytes.data(), &w, sizeof w);
        for (std::size_t i = 0; i < turn.commands.size(); ++i) {
            const game::Command& from = turn.commands[i];
            const WireCommand c{from.x, from.y, from.room, std::uint8_t(from.kind), from.player};
            std::memcpy(bytes.data() + sizeof w + i * sizeof c, &c, sizeof c);
        }
        for (std::size_t link = 0; link < links_.size(); ++link)
            if (links_[link] != nullptr) { links_[link]->send(kMessageTurn, bytes.data(), bytes.size()); sentAt_[link] = Clock::now(); }
        keep(side_, tick, std::move(bytes));
    }
    // Side `s` plays no turn after `last`: what it sent later (it had none to answer to) is dropped.
    void leave(std::uint32_t s, std::uint64_t last) {
        if (s >= sides_ || s == side_ || last_[s] != ~0ull) return;
        last_[s] = last;
        turns_[s].erase(turns_[s].upper_bound(last), turns_[s].end());
    }
    // The others' hashes against this side's own for the same tick, as far as both are known.
    void compare() {
        std::size_t kept = 0;
        for (const auto& [tick, hash] : theirs_) {
            const auto own = mine_.find(tick);
            if (own == mine_.end()) {
                if (tick > next_) theirs_[kept++] = {tick, hash};  // this side is not there yet
                continue;  // (else: a tick this side took no hash at - nothing to compare with)
            }
            ++compared_;
            if (own->second != hash && tick < desync_) desync_ = tick;
        }
        theirs_.resize(kept);
        while (mine_.size() > 4096) mine_.erase(mine_.begin());  // the others are at most `delay` behind: long past
    }
    std::vector<std::shared_ptr<Socket>> links_;
    std::uint32_t side_, sides_, delay_;
    std::uint64_t next_ = 0, desync_ = ~0ull, compared_ = 0;
    std::vector<game::Command> collected_;
    std::uint32_t control_ = 0;
    std::vector<std::map<std::uint64_t, Turn>> turns_;   // a side's turns waiting to be played, this side's too
    std::vector<std::uint64_t> last_;                    // a side's last turn once it has gone; ~0: it is in the game
    std::map<std::uint32_t, std::uint64_t> heard_;       // the host's: the latest turn each guest has sent
    std::map<std::uint64_t, std::uint64_t> mine_;        // this side's state hashes by tick
    std::vector<std::pair<std::uint64_t, std::uint64_t>> theirs_;  // the others', waiting for this side's
    std::vector<Socket::Message> messages_;
    std::string error_;
    // Links that drop (rejoin()).
    std::vector<std::map<std::uint64_t, std::vector<std::uint8_t>>> history_;  // a side's last turns as sent
    std::vector<Clock::time_point> heardAt_, sentAt_, droppedAt_;              // a link: last heard, last sent to, when it dropped (none: epoch)
    Clock::time_point triedAt_{};
    std::vector<bool> said_;  // a link whose side said it leaves (not waited for)
    std::shared_ptr<Socket> listener_;
    std::vector<std::pair<std::shared_ptr<Socket>, Clock::time_point>> back_;  // connected during the game, not yet said who
    std::vector<std::uint64_t> tokens_;
    std::string hostAddress_;
    std::uint16_t hostPort_ = 0;
    std::uint64_t token_ = 0;
    double holdSeconds_ = 0;
};

}  // namespace dk2::net
