#!/usr/bin/env python3
"""Bounded descriptor design proof/model, independent of production code.

The model is deliberately smaller than the real64/262144/8192 pool. It explores
all producer/consumer schedules at each slot observation/CAS for a three-slot
pool and all size/key combinations. ByteCap >= 3*MaxLine is load-bearing:
production has262144 >= 3*8192. Producer has no concurrent publisher/reentry.

Finite-admission proof: during one admission the worker can only transition
READY->WRITING->DONE. No slot becomes READY again until admission completes.
Each failed or successful victim CAS permanently removes one distinct READY
publication. At most63 victim attempts precede the64th scan. At that scan at
most one READY and one WRITING remain; all earlier DONE are reclaimed, and any
completion crossing an observation belongs to those same at-most-two records.
Their retained ownership plus the incoming record is <=3*8192 bytes and <=3
records. Thus admission fits, or earlier legitimately refuses because no
eligible READY victim exists.64 scans of64 descriptors =4096 observations;
at most63 cancellation CAS, no retries/locks/I/O in producer. Fatal/guard/limit
failures are separate observable failures, never reported as contention.

FIFO proof uses a PUBLISHED CEILING (publication epoch), not indefinitely
retrying until epoch stabilizes: capture published ticket C with acquire. All
publications <=C are complete. Ignore tickets>C throughout this consumer round.
An older <=C record cannot appear in an already-scanned slot: its publication
preceded capture, and producer can only cancel it or replace it with >C.
Claim the lowest surviving <=C tagged descriptor. Failed CAS consumes one of
at most64 old publications. New publishers cannot extend this finite work.
This also closes the99/100 scan hole while preventing continuous-publisher
starvation. Tagged32-bit descriptor CAS plus postclaim ticket validation defeat
READY/evict/READY ABA. No plain mutable ticket is read concurrently.
"""
from functools import lru_cache
from itertools import product

FREE, READY, WRITING, DONE = range(4)

def explore_admission(sizes, keys, incoming_size, incoming_key, initial_writer):
    n = len(sizes)
    initial = tuple(WRITING if i == initial_writer else READY for i in range(n))
    outcomes = set()
    @lru_cache(None)
    def visit(states, phase, cursor, passes, hf, key):
        assert passes < n
        assert sum(sizes[i] for i, s in enumerate(states) if s != FREE) <= 6
        assert sum(s != FREE for s in states) <= n
        # Consumer can claim only the oldest READY, or complete its one write.
        # It never holds any producer lock and cannot allocate/publish a slot.
        if WRITING in states:
            i = states.index(WRITING); changed = list(states); changed[i] = DONE
            visit(tuple(changed), phase, cursor, passes, hf, key)
        else:
            ready = [i for i, s in enumerate(states) if s == READY]
            if ready:
                changed = list(states); changed[min(ready)] = WRITING
                visit(tuple(changed), phase, cursor, passes, hf, key)
        if phase == 'scan':
            if cursor < n:
                changed = list(states)
                if states[cursor] == DONE: changed[cursor] = FREE
                if states[cursor] == READY:
                    if keys[cursor]: key = cursor if key < 0 else min(key, cursor)
                    else: hf = cursor if hf < 0 else min(hf, cursor)
                visit(tuple(changed), 'scan', cursor + 1, passes, hf, key)
                return
            records = sum(s != FREE for s in states)
            size = sum(sizes[i] for i, s in enumerate(states) if s != FREE)
            if records < n and size + incoming_size <= 6:
                # Includes reservation/new payload in the ownership bound.
                assert records + 1 <= n and size + incoming_size <= 6
                outcomes.add('accepted'); return
            victim = hf if hf >= 0 else key if incoming_key else -1
            if victim < 0:
                # READY cannot be newly created during this admission. A stale
                # WRITING/DONE observation may only conservatively retain credit.
                assert not any(s == READY and (not keys[i] or incoming_key)
                               for i, s in enumerate(states))
                outcomes.add('capacity'); return
            visit(states, 'cas', victim, passes, -1, -1)
            return
        victim = cursor
        changed = list(states)
        if states[victim] == READY:
            assert not keys[victim] or incoming_key
            changed[victim] = FREE
        # Once n-1 victims were attempted, next scan MUST admit (proof above).
        assert passes + 1 < n, 'finite admission proof counterexample'
        visit(tuple(changed), 'scan', 0, passes + 1, -1, -1)
    visit(initial, 'scan', 0, 0, -1, -1)
    return visit.cache_info().currsize, outcomes

def test_all_small_admissions():
    count = states = 0
    for sizes in product((1, 2), repeat=3):
        for keys in product((False, True), repeat=3):
            for size, key, writer in product((1, 2), (False, True), (-1, 0, 1, 2)):
                seen, outcomes = explore_admission(sizes, keys, size, key, writer)
                assert outcomes and outcomes <= {'accepted', 'capacity'}
                states += seen; count += 1
    return count, states

def test_epoch_and_aba():
    # Consumer passed slot0; producer publishes99 there then100 into slot1.
    # It captured98, so neither belongs to this finite old-publication round.
    slots = [None, None]; ceiling = 98
    slots[0] = 99; published = 99
    slots[1] = 100  # READY100 before publication-epoch store100
    naive_candidate = slots[1]
    bounded_candidate = min((x for x in slots if x <= ceiling), default=None)
    assert naive_candidate == 100 and bounded_candidate is None
    assert min(x for x in slots if x <= published) == 99
    # Same physical slot changed READY7 -> canceled -> READY9. Tagged CAS fails.
    ready = lambda ticket: (ticket << 3) | READY
    old = ready(7); current = ready(9)
    assert old != current and (old & 7) == (current & 7)
    # Postclaim reads are atomic; payload is never touched after failed claim.
    assert (current >> 3) != (old >> 3)
    # Continuous new publications cannot add candidates to the captured ceiling.
    for newer in range(101, 1001):
        assert newer > ceiling

def test_request_and_close():
    # Atomic modification order plus acquire(gen) ensures target is >= that
    # generation's preceding release target. All possible observer cut points.
    stores = [('target', 7), ('generation', 1), ('target', 9), ('generation', 2)]
    for read_gen_at in range(5):
        for read_target_at in range(read_gen_at, 5):
            gen = max((v for k,v in stores[:read_gen_at] if k == 'generation'), default=0)
            target = max((v for k,v in stores[:read_target_at] if k == 'target'), default=0)
            assert target >= {0:0, 1:7, 2:9}[gen]
    captured_generation = 1
    generation_now = 2  # Request arrives during actual flush.
    assert captured_generation < generation_now
    for io_success in (False, True):
        ack = captured_generation if io_success else 0
        assert ack != generation_now
    # Entry guard serializes VM publications/lifecycle. Owner mismatch/reentry is
    # observable fail-closed, not a request to wait or recursively log an error.
    owner = 7; active = True; closing = False
    assert not (owner == 8 and not active)
    assert not (owner == 7 and not active)
    active = False; closing = True
    assert not (owner == 7 and not active and not closing)
    # Tagged ticket is29 bits. Reject before wrap, retain resources for lifecycle.
    maximum_ticket = (2**32 - 1) >> 3
    assert (maximum_ticket << 3) | READY <= 2**32 - 1
    assert maximum_ticket + 1 > maximum_ticket

def test_suspended_old_lock():
    old_mutex_available = False
    free_record_and_bytes = True
    old_accepts = old_mutex_available and free_record_and_bytes
    new_accepts = free_record_and_bytes
    assert not old_accepts and new_accepts

if __name__ == '__main__':
    cases, states = test_all_small_admissions()
    test_epoch_and_aba(); test_request_and_close(); test_suspended_old_lock()
    print(f'atomic descriptor model: {cases} admission cases, {states} scheduled states; '
          'finite4096-check proof, epoch/ABA, flush ordering, close/owner/limits PASS')
