/* It includes no header, so the type name the pass writes here is the compiler's own. */
unsigned int addr_raw_of(void *p)
{
    return (unsigned int)p;
}

void *addr_raw(void *p)
{
    return (void *)addr_raw_of(p);
}
