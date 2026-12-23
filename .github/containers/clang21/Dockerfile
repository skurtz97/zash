# Prebuilt Linux toolchain for zash CI.
#
# Clang 21 matches IBM Open XL C/C++ 2.2 (clang 21.1), so Linux builds,
# clang-tidy, clang-format and sanitizers run with the same front end as
# the z/OS build.  Published as
# ghcr.io/<owner>/zash-toolchain:clang21 by .github/workflows/toolchain.yml.
FROM docker.io/library/ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN set -eux; \
    apt-get update; \
    apt-get install -y --no-install-recommends ca-certificates curl gnupg; \
    v=21; \
    fpr=6084F3CF814B57C1CF12EFD515CF4D18AF4F7421; \
    key=/etc/apt/keyrings/apt.llvm.org.asc; \
    install -d -m 0755 /etc/apt/keyrings; \
    curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key | \
        tee "$key" >/dev/null; \
    got=$(gpg --show-keys --with-colons "$key" | \
        awk -F: '/^fpr/ { print $10; exit }'); \
    if [ "$got" != "$fpr" ]; then \
        echo "apt.llvm.org key is $got, expected $fpr" >&2; \
        exit 1; \
    fi; \
    . /etc/os-release; \
    echo "deb [signed-by=$key] https://apt.llvm.org/$VERSION_CODENAME/ llvm-toolchain-$VERSION_CODENAME-$v main" | \
        tee /etc/apt/sources.list.d/llvm-$v.list >/dev/null; \
    apt-get update; \
    apt-get install -y --no-install-recommends \
        bash binutils bzip2 clang-$v clang-format-$v clang-tidy-$v \
        coreutils curl diffutils findutils gawk git gnupg grep gzip \
        libc6-dev libcap2-bin libclang-rt-$v-dev lua5.4 ninja-build procps python3 \
        sed tar xz-utils; \
    rm -rf /var/lib/apt/lists/*; \
    ln -sf /usr/bin/clang-$v /usr/local/bin/clang; \
    ln -sf /usr/bin/clang++-$v /usr/local/bin/clang++; \
    ln -sf /usr/bin/clang-format-$v /usr/local/bin/clang-format; \
    ln -sf /usr/bin/clang-tidy-$v /usr/local/bin/clang-tidy; \
    lua -v; \
    ninja --version; \
    clang --version; \
    clang-format --version; \
    clang-tidy --version

ENV CC=clang \
    CLANG_FORMAT=clang-format \
    CLANG_TIDY=clang-tidy
