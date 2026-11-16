| # | Seeded bug | checksum | checksum+poison | checksum+recycle | lincheck | lincheck+poison | lincheck+recycle | Patterns seen (all linearizability runs) |
|---|---|---|---|---|---|---|---|---|
| 0 | none (the real queue) | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 |  |
| 1 | hazard pointer published but never re-validated | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 |  |
| 2 | retired nodes freed immediately | 2/20 (2 crash) | 0/20 | 20/20 (20 crash) | 9/20 (9 crash) | 0/20 | 10/20 (2 caught, 5 crash, 3 timeout) | repeat x1, order x1 |
| 3 | value read after the hazard is cleared | 19/20 (19 caught) | 19/20 (19 caught) | 20/20 (20 caught) | 15/20 (15 caught) | 14/20 (14 caught) | 9/20 (9 caught) | fresh x26, repeat x12 |
| 4 | 'empty' returned without checking for a lagging tail | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 |  |
| 5 | node linked with a plain store instead of a CAS | 20/20 (20 crash) | 20/20 (20 crash) | 20/20 (20 crash) | 20/20 (20 crash) | 20/20 (20 crash) | 20/20 (20 crash) |  |
| 6 | node published with relaxed ordering | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 |  |
| 7 | dequeuer does not help a lagging tail | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 | 0/20 |  |
| 8 | elimination backoff (a stack trick) applied to the queue | 0/20 | 0/20 | 0/20 | 20/20 (20 caught) | 20/20 (20 caught) | 20/20 (20 caught) | order x60 |
