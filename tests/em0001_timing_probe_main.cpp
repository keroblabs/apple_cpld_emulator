int run_em0001_timing_tests(const char *trace_path);

int main(int argc, char **argv)
{
    return run_em0001_timing_tests(argc > 1 ? argv[1] : nullptr);
}
