// Host tests for the STA retry policy.
// Run: SOURCES/WEBAPP/ESP32/test/run.sh (runs all host tests)
#include <cassert>
#include <cstdio>
#include "../aurora/staretry.h"

static void firstUpdateStartsConnecting()
{
  StaRetry retry;
  assert(retry.update(false, 0) == StaRetry::BEGIN);
  assert(retry.update(false, 250) == StaRetry::NONE);
}

// Every kind of failure (wrong password, SSID not found, ...) looks the same
// from here: the attempt did not reach "connected" within 15 s.
static void unreachableNetworkStopsAfterThreeAttempts()
{
  StaRetry retry;
  assert(retry.update(false, 0) == StaRetry::BEGIN);
  assert(retry.update(false, 14999) == StaRetry::NONE);
  assert(retry.update(false, 15000) == StaRetry::BEGIN);   // 1st failure, retry
  assert(retry.update(false, 30000) == StaRetry::BEGIN);   // 2nd failure, retry
  assert(retry.update(false, 45000) == StaRetry::STOP);    // 3rd failure, give up
  assert(retry.update(false, 50000) == StaRetry::NONE);
}

static void afterStopRetriesOnceEvery60s()
{
  StaRetry retry;
  retry.update(false, 0);
  retry.update(false, 15000);
  retry.update(false, 30000);
  assert(retry.update(false, 45000) == StaRetry::STOP);
  assert(retry.update(false, 104999) == StaRetry::NONE);
  assert(retry.update(false, 105000) == StaRetry::BEGIN);  // 60 s later: one try
  assert(retry.update(false, 119999) == StaRetry::NONE);
  assert(retry.update(false, 120000) == StaRetry::STOP);   // failed again, stop
  assert(retry.update(false, 179999) == StaRetry::NONE);
  assert(retry.update(false, 180000) == StaRetry::BEGIN);
}

static void lostConnectionGetsFreshAttempts()
{
  StaRetry retry;
  retry.update(false, 0);
  retry.update(false, 15000);                              // 1 failure
  retry.update(false, 30000);                              // 2 failures
  assert(retry.update(true, 31000) == StaRetry::NONE);     // connected: reset
  assert(retry.update(true, 90000) == StaRetry::NONE);
  assert(retry.update(false, 100000) == StaRetry::BEGIN);  // link lost
  assert(retry.update(false, 115000) == StaRetry::BEGIN);  // 3 tries again
  assert(retry.update(false, 130000) == StaRetry::BEGIN);
  assert(retry.update(false, 145000) == StaRetry::STOP);
}

// The boot join: the AP waits for the first attempt, so it can't hold the
// radio on its own channel while the STA joins.
static void bootJoinIsPendingUntilTheFirstAttemptEnds()
{
  StaRetry retry;
  assert(retry.bootJoinPending(0));                        // before the first update
  retry.update(false, 0);
  assert(retry.bootJoinPending(14999));
  assert(!retry.bootJoinPending(15000));                   // first attempt timed out
  retry.update(false, 15000);                              // 2nd attempt
  assert(!retry.bootJoinPending(15250));                   // over for good
}

static void bootJoinEndsWhenConnected()
{
  StaRetry retry;
  retry.update(false, 0);
  retry.update(true, 5000);
  assert(!retry.bootJoinPending(5000));
  retry.update(false, 60000);                              // link lost later
  assert(!retry.bootJoinPending(60250));                   // not a boot join again
}

int main()
{
  bootJoinIsPendingUntilTheFirstAttemptEnds();
  bootJoinEndsWhenConnected();
  lostConnectionGetsFreshAttempts();
  firstUpdateStartsConnecting();
  unreachableNetworkStopsAfterThreeAttempts();
  afterStopRetriesOnceEvery60s();
  printf("all tests passed\n");
  return 0;
}
