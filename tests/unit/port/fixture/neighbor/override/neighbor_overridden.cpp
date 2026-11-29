// sonar-override: fixture .text:0x80003E80 change
// The override's text reads as its author writes it, which the census leaves out.
u32 neighbor_overridden(void)
{
    return ((NeighborPair *)&second_half)->second[0];
}
