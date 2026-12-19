/* The cell projection can collapse the SDK reciprocal sequence only when
 * this divider owns the entire arithmetic register window. */
BwIoAccessHook ctr_cell_divider(void)
{
    return access_hook;
}
