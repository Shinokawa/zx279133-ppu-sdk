// All loop forms, continue, and a compile-time const bound.
hook routed_fastpath;
const u8 limit = 3;
u8 proto = pkt.l3.u8[9];
u8 count = 0;
for (u8 index = 0; index < limit; index = index + 1) {
    if (index == 1) {
        continue;
    }
    count = count + 1;
}
while (count > 0) {
    count = count - 1;
}
do {
    count = count + 1;
} while (count < 2);
if (count == 2 && proto == 17) trap(); else return;
