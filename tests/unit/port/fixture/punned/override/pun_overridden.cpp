// sonar-override: fixture .text:0x80003B80 change
// The override's text reads as its author writes it: the pass lists its reads apart, and fails on none.
u32 pun_overridden(PunPlacement *placement)
{
    return ((PunDescriptor *)placement)->flags;
}
