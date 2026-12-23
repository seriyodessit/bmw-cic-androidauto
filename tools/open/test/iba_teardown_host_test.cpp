// upstream-1218 host test (issue 31 port): IbaState teardown when another client (reverse camera) took
// sink 1: a rejected STOP/DISCONNECT is counted as done, a skipped STOP moves on, nothing else changes.
#include <stdio.h>
#include "iba_state.h"
static int bad;
#define EXPECT(c, m) do { if (!(c)) { printf("BAD %s\n", m); ++bad; } else printf("ok  %s\n", m); } while (0)
static IbaState playing() {   // DVD mode session: AUDIO, CONNECT, START, SHOW done
    IbaState s; s.checked(); long t = 1;
    const IbaOp ops[] = {IBA_AUDIO, IBA_CONNECT, IBA_START, IBA_SHOW};
    for (IbaOp op : ops) { if (s.next() != op) printf("setup: next %d != %d\n", s.next(), op); s.issue(op, 7, t); s.ack(op, 7, 1); }
    s.stopping = 1; return s;
}
int main() {
    IbaState s = playing();
    EXPECT(s.next() == IBA_STOP, "stopping: STOP next");
    s.issue(IBA_STOP, 9, 2); s.ack(IBA_STOP, 9, 0);                    // CIC rejects (camera owns the sink)
    EXPECT(s.next() == IBA_FAILED, "rejected STOP -> FAILED (the old lock-up)");
    EXPECT(s.settle_taken(IBA_STOP) == 1 && s.next() == IBA_DISCONNECT, "settle_taken(STOP) -> DISCONNECT next");
    s.issue(IBA_DISCONNECT, 10, 3); s.ack(IBA_DISCONNECT, 10, 0);
    EXPECT(s.settle_taken(IBA_DISCONNECT) == 1 && s.next() == IBA_RELEASE, "settle_taken(DISCONNECT) -> RELEASE next");
    EXPECT(s.settle_taken(IBA_RELEASE) == 0, "settle_taken refuses other ops");
    IbaState k = playing();
    EXPECT(k.skip(IBA_STOP, 4) == 1 && k.result[IBA_STOP] == 1 && k.next() == IBA_DISCONNECT, "skip(STOP) -> DISCONNECT next");
    EXPECT(k.skip(IBA_STOP, 5) == 0, "skip twice refused");
    IbaState n = playing(); n.stopping = 0;
    EXPECT(n.settle_taken(IBA_STOP) == 0, "settle_taken only while stopping");
    IbaState p = playing(); p.issue(IBA_STOP, 9, 2);                   // pending, no answer yet
    EXPECT(p.settle_taken(IBA_STOP) == 0 && p.next() == IBA_WAIT, "pending STOP is not settled");
    printf("IBA TEARDOWN HOST TEST: %s\n", bad ? "FAILED" : "OK");
    return bad != 0;
}
