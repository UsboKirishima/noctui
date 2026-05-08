SECTIONS
{
    .micro_tests : {
        __micro_tests_start = .;
        KEEP (*(SORT_BY_NAME(.micro_tests)))
        __micro_tests_stop = .;
    }
}
INSERT AFTER .fini_array;
