// Host test. Each next() follows a completed exchange or a timeout.
#include "components/grundfos_lc231/geni_poll.h"

#include <cassert>

using namespace esphome::grundfos_lc231;

int main() {
  // Identity strings run once per connection, never in the recurring batches.
  for (uint32_t id : {0x02, 0x03, 0x05, 0x15, 0x3C, 0x3D}) {
    auto matches = [id](const RequestSpec &r) { return r.kind == RequestKind::STRING && r.id == id; };
    assert(std::ranges::count_if(SESSION_REQUESTS, matches) == 1);
    assert(std::ranges::none_of(FAST_REQUESTS, matches));
    assert(std::ranges::none_of(REGULAR_REQUESTS, matches));
    assert(std::ranges::none_of(SLOW_REQUESTS, matches));
  }

  PollSchedule polls;
  const uint32_t start = UINT32_MAX - 1000;
  polls.start(start);
  for (const auto &request : FAST_REQUESTS)
    assert(polls.next(start).value().id == request.id);
  for (const auto &request : SESSION_REQUESTS)
    assert(polls.next(start).value().id == request.id);
  for (const auto &request : REGULAR_REQUESTS)
    assert(polls.next(start).value().id == request.id);
  for (const auto &request : SLOW_REQUESTS)
    assert(polls.next(start).value().id == request.id);
  assert(SLOW_REQUESTS[std::size(SLOW_REQUESTS) - 1].id == 0x5827D7);
  polls.start_history();
  assert(polls.next(start + 1999).value().id == HISTORY_FIRST);
  for (const auto &request : FAST_REQUESTS)
    assert(polls.next(start + 2000).value().id == request.id);
  assert(polls.next(start + 2000).value().id == HISTORY_FIRST + 1);

  // A slow scan still allows the next regular alarm and warning checks.
  bool alarm = false, warning = false;
  uint32_t slot = HISTORY_FIRST + 2;
  bool finished = false;
  for (int i = 0; i < 80; i++) {
    auto request = polls.next(start + 30000);
    assert(request);
    if (request->kind == RequestKind::VERIFY_HISTORY) {
      assert(request->id == 0x5827D7);
      finished = true;
      break;
    }
    assert(request->id != 0x5827D7);
    alarm |= request->id == 0x580000;
    warning |= request->id == 0x58000B;
    if (request->id >= HISTORY_FIRST && request->id <= HISTORY_LAST) {
      assert(alarm && warning);
      assert(request->id == slot++);
    }
  }
  assert(finished && slot == HISTORY_LAST + 1);
  assert(!polls.next(start + 30000));

  // An overloaded link must still advance history. Reconnection cancels the old scan.
  polls.set_intervals(1, 1, 1);
  polls.start(0);
  uint32_t now = 0;
  while (polls.next(now++).value().id != 0x5827D7)
    assert(now < 500);
  polls.start_history();
  while (polls.next(now++).value().id != HISTORY_FIRST)
    assert(now < 1000);
  polls.start(now);
  for (const auto &request : FAST_REQUESTS)
    assert(polls.next(now).value().id == request.id);
  assert(polls.next(now).value().kind == RequestKind::STRING);
}
