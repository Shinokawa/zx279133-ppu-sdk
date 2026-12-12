// Inline functions expand into ordinary register instructions.
inline u8 add(u8 left, u8 right)
{
    return left + right;
}

hook routed_fastpath;
u8 value = add(20, 22);
return;
