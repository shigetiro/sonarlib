// SPDX-License-Identifier: GPL-3.0-or-later
// MusyX 2.0 sequencer instance management and MIDI-set state.
#include "internal.hpp"

namespace sonar::newsyx {
namespace {

SeqInstance* find_seq(Engine& e, uint32_t seq_id) {
    if (seq_id == kInvalidId)
        return nullptr;
    for (auto& s : e.seqs) {
        if (s.active && s.public_id == seq_id)
            return &s;
    }
    return nullptr;
}

} // namespace

void seq_init(Engine& e) {
    e.next_seq_id = 1;
    for (auto& s : e.seqs)
        s = SeqInstance{};
}

void seq_shutdown(Engine& e) {
    for (auto& s : e.seqs)
        s = SeqInstance{};
}

uint32_t seq_play_ex(Engine& e, uint16_t group_id, uint16_t song_id, const void* arrfile, const void* play_para,
                     uint8_t studio) {
    (void)arrfile;
    (void)play_para;
    if (!e.initialized)
        return kInvalidId;
    for (uint32_t i = 0; i < kMaxSeqInstances; ++i) {
        if (!e.seqs[i].active) {
            SeqInstance& s = e.seqs[i];
            s = SeqInstance{};
            s.active = true;
            uint32_t id = e.next_seq_id++;
            if (id == kInvalidId)
                id = e.next_seq_id++;
            s.public_id = id;
            s.group_id = group_id;
            s.song_id = song_id;
            s.studio = studio < e.num_studios ? studio : 0u;
            s.midi_set = static_cast<uint8_t>(i);
            return id;
        }
    }
    return kInvalidId;
}

void seq_speed(Engine& e, uint32_t seq_id, uint16_t speed) {
    if (SeqInstance* s = find_seq(e, seq_id))
        s->speed = speed;
}

void seq_continue(Engine& e, uint32_t seq_id) { (void)find_seq(e, seq_id); }

void seq_mute(Engine& e, uint32_t seq_id, uint32_t mask1, uint32_t mask2) {
    if (SeqInstance* s = find_seq(e, seq_id)) {
        s->track_mute[0] = mask1;
        s->track_mute[1] = mask2;
    }
}

void seq_volume(Engine& e, uint8_t volume, uint16_t time_ms, uint32_t seq_id, uint8_t mode) {
    if (SeqInstance* s = find_seq(e, seq_id))
        synth_set_volume(e, volume, time_ms, s->vgroup, mode, seq_id);
}

void seq_stop(Engine& e, uint32_t seq_id) {
    if (SeqInstance* s = find_seq(e, seq_id))
        *s = SeqInstance{};
}

void seq_pause(Engine& e, uint32_t seq_id) { (void)find_seq(e, seq_id); }

uint8_t seq_get_private_id(const Engine& e, uint32_t seq_id) {
    if (seq_id == kInvalidId)
        return 0xFF;
    for (uint32_t i = 0; i < kMaxSeqInstances; ++i) {
        if (e.seqs[i].active && e.seqs[i].public_id == seq_id)
            return static_cast<uint8_t>(i);
    }
    return 0xFF;
}

} // namespace sonar::newsyx
