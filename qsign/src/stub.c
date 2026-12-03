/* empty stub library used to satisfy DT_NEEDED entries under RTLD_LAZY */
static int ds_stub_anchor;
int ds_stub_anchor_fn(void) { return ds_stub_anchor; }
