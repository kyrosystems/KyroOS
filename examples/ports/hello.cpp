extern "C" void print(const char *);
template <int Answer> struct Check {
    static constexpr bool correct = Answer == 42;
};
extern "C" int main(int, char **) {
    static_assert(Check<6 * 7>::correct);
    print("PORT-CPP-OK\n");
    return 0;
}
