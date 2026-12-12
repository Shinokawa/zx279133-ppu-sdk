// Regression: a malformed intrinsic argument used to leave a NULL expression.
inline u8 mark()
{
	set_l2_tci(0xabc -);
	return 1;
}

hook routed_fastpath;
return;
