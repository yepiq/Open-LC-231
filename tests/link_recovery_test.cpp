#include "components/grundfos_lc231/link_recovery.h"

#include <cassert>

using esphome::grundfos_lc231::LinkRecovery;
using Action = LinkRecovery::Action;

int main() {
  LinkRecovery retry;
  assert(!retry.recovering() && !retry.waiting());
  uint32_t now = UINT32_MAX - 1000;
  for (uint32_t delay : {5000, 10000, 20000, 40000, 80000, 160000, 300000, 300000}) {
    assert(retry.fail(now));
    assert(!retry.fail(now + 1));  // A second callback for the same disconnect.
    assert(retry.delay_ms() == delay);
    assert(retry.next(now, false) == Action::WAIT);
    if (delay == 20000)
      assert(retry.next(now, true) == Action::RESTART_BLE);
    assert(retry.next(now + delay - 1, true) == Action::WAIT);
    now += delay;
    assert(retry.next(now, false) == Action::WAIT);
    assert(retry.next(now, true) == Action::RESUME);
    assert(!retry.waiting() && retry.recovering());
  }
  // A maintenance switch-off cancels retries, including a queued restart.
  retry.fail(now);
  retry.reset();
  assert(retry.next(now + 1800000, true) == Action::WAIT);
  assert(!retry.recovering());
  assert(retry.fail(now));
  assert(retry.delay_ms() == 5000);

  // Bound retries even when the peer advertises immediately after every failure.
  LinkRecovery persistent;
  unsigned attempts = 0, restarts = 0;
  uint32_t last_restart = 0;
  for (now = 0; now < 86400000; now += 1000) {
    if (!persistent.waiting()) {
      assert(persistent.fail(now));
      ++attempts;
    }
    if (persistent.next(now, true) == Action::RESTART_BLE) {
      assert(!restarts || now - last_restart >= 1800000);
      ++restarts;
      last_restart = now;
    }
  }
  assert(attempts <= 295 && attempts > 280);
  assert(restarts > 1 && restarts <= 48);
}
