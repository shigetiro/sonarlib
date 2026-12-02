// sonar-override: fixture .text:0x80003BC0 change
// The override's text stays as its author writes it: the pass says the console's size in a copy of it the tree holds.
PoolChild *pool_overridden(void)
{
    return new PoolChild(8);
}
