// sonar-override: fixture .text:0x80003F60 change
// The override's text reads as its author writes it: the pass leaves it, and it calls the conversion by name.
u32 cvt_overridden(f32 value)
{
    return __cvt_fp2unsigned(value);
}
