// Regression: set_l2_tci() without an argument used to crash the semantic pass.
hook routed_fastpath;
set_l2_tci();
return;
