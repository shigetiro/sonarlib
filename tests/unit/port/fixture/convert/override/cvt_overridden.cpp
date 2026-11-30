// sonar-override: fixture .text:0x80003F60 change
// The override's text stays as its author writes it: the pass wraps its conversions in a copy of it the tree holds,
// and leaves the one it calls by name.
u32 cvt_overridden(f32 value)
{
    s16 narrow = value;
    u32 n = value;
    n += value;
    return __cvt_fp2unsigned(value) + n + (u32)(narrow + 1);
}
