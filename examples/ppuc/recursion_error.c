inline u8 recurse(u8 value)
{
    if (value == 0) return 0;
    return recurse(value - 1);
}

hook routed_fastpath;
u8 value = recurse(1);
return;
