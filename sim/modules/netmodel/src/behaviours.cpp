#include "netlab/netmodel/behaviours.hpp"

namespace netlab::netmodel::behaviours {

void PeriodicSource::setup(ModuleSetup& s) { sent_stat_ = &s.stat("Traffic Source.Traffic Sent (packets/sec)", StatKind::SumPerTime); }

void PeriodicSource::begin(ModuleContext& c) {
    if (count_ != 0 && sent_ >= count_) return;
    c.schedule_self(start_, 0);
}

void PeriodicSource::on_self(ModuleContext& c, std::uint32_t code, std::uint64_t) {
    if (code != 0) return;
    auto pk = packet::Packet::abstract(c.ids(), c.now(), size_);
    (void)c.send(0, std::move(pk));
    ++sent_;
    if (sent_stat_) sent_stat_->record(c.now(), 1.0);
    if (count_ == 0 || sent_ < count_) c.schedule_self(interval_, 0);
}

void Forwarder::on_packet(ModuleContext& c, unsigned, packet::Packet p) {
    ++n_;
    (void)c.send(out_, std::move(p));
}

void Sink::setup(ModuleSetup& s) {
    pk_stat_ = &s.stat("Traffic Sink.Traffic Received (packets/sec)", StatKind::SumPerTime);
    delay_stat_ = &s.stat("Traffic Sink.End-to-End Delay (seconds)", StatKind::Sample);
}

void Sink::on_packet(ModuleContext& c, unsigned, packet::Packet p) {
    ++n_;
    bits_ += p.size_bits();
    last_ = c.now();
    if (pk_stat_) pk_stat_->record(c.now(), 1.0);
    if (delay_stat_) delay_stat_->record(c.now(), (c.now() - p.creation_time()).seconds());
}

}  // namespace netlab::netmodel::behaviours
