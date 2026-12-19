#include "components/grundfos_lc231/history.h"

#include <cassert>

using namespace esphome::grundfos_lc231;

static EventHistory history(uint16_t head, uint16_t count = 40) {
  EventHistory log;
  log.begin(head, count, 40);
  for (uint16_t i = 0; i < count; ++i) {
    uint16_t id = head - i;
    log.add({id, 9, 6, 1, uint8_t(1 + (id % 4)), 123, 0});
  }
  assert(log.complete(head, count, 40));
  return log;
}

int main() {
  auto first = history(74);
  auto checkpoint = first.reconcile(std::nullopt);
  assert(!first.next_event(checkpoint) && checkpoint.alarms == 0 && checkpoint.warnings == 0);
  auto second = history(86);
  auto pending = second.reconcile(checkpoint);
  assert(pending.alarms == 3 && pending.warnings == 3 && pending.gaps == 0);
  for (int id = 75; id <= 86; ++id) {
    // A restart while draining a backlog must preserve both cursors.
    pending = second.reconcile(pending);
    auto *record = second.next_event(pending);
    assert(record && record->event_id == id);
    pending.announced = record->event_id;
  }
  assert(!second.next_event(pending) && pending.alarms == 3 && pending.warnings == 3);
  assert(!second.complete(87, 40, 40));
  assert(!second.complete(86, 39, 40));
  second.add(second.records[5]);
  assert(!second.complete(86, 40, 40));
  second.begin(86, 40, 40);
  assert(!second.complete(86, 40, 40));
  second.begin(86, 255, 40);
  assert(!second.complete(86, 255, 40));
  auto empty = history(0, 0);
  assert(!empty.next_event(empty.reconcile(std::nullopt)));

  auto wrap = history(1);
  auto cur = wrap.reconcile(history(65534).reconcile(std::nullopt));
  for (auto id : {65535, 0, 1}) {
    assert(wrap.next_event(cur)->event_id == id);
    cur.announced = id;
  }
  assert(!wrap.next_event(cur) && cur.gaps == 0);
  auto reset = first.reconcile(pending);
  assert(reset.gaps == 1 && !first.next_event(reset));
  auto overflow = history(150);
  auto gap = overflow.reconcile(pending);
  assert(gap.gaps == 1 && overflow.next_event(gap)->event_id == 111);
  assert(overflow.reconcile(gap) == gap);
  auto partial = history(88, 2);
  assert(partial.next_event(partial.reconcile(pending))->event_id == 87);

  // HA offline across two good scans. Count each appearance once even if
  // the oldest unpublished records roll out of the ring before HA returns.
  auto backlog = second.reconcile(checkpoint);
  auto newer = history(122);
  auto recovered = newer.reconcile(backlog);
  assert(recovered.gaps == 1 && recovered.alarms == 12 && recovered.warnings == 12);
  assert(newer.next_event(recovered)->event_id == 83);
  assert(newer.reconcile(recovered) == recovered);

  auto missing = history(122);
  missing.begin(122, 40, 40);
  for (const auto &record : newer.records)
    if (record.event_id != 90)
      missing.add(record);
  assert(!missing.complete(122, 40, 40));
  missing.add(newer.records[122 - 90]);
  assert(missing.complete(122, 40, 40));
}
