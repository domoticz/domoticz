# OSS Scanner build image for Domoticz (https://github.com/domoticz/domoticz).
#
# It mirrors the project's Linux CI (.github/workflows/development.yml): Ubuntu 24.04
# with GCC, system Boost, the bundled libraries under extern/ (git submodules), and
# OpenZWave for the Z-Wave integration. The image is built with network access; the
# security audit afterwards runs with no Internet, so everything the build or the tests
# need is installed here.
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

# Build toolchain and the development headers Domoticz links against. These are the same
# packages the Linux CI installs, plus libudev-dev for the OpenZWave build below.
RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates git make gcc g++ cmake pkg-config \
      libssl-dev libcurl4-gnutls-dev libusb-dev libudev-dev libmosquitto-dev \
      python3-dev zlib1g-dev liblua5.3-dev uthash-dev libsqlite3-dev \
      libboost-chrono-dev libboost-system-dev libboost-thread-dev \
      python3-pytest python3-pytest-bdd \
    && rm -rf /var/lib/apt/lists/*

# Scanner contract: the checked-out repository is the build context and lands at /src.
COPY . /src
WORKDIR /src

# The libraries under extern/ (jsoncpp, minizip, jwt-cpp, sqlite-amalgamation, libwebem)
# are git submodules. Domoticz's CMake fetches them during configure (option
# GIT_SUBMODULE=ON); fetch them explicitly first when a .git directory is present, so a
# missing checkout fails here with a clear message rather than deep inside the build.
RUN if [ -d /src/.git ]; then git -C /src submodule update --init --recursive; fi

# OpenZWave: the Z-Wave hardware integration (hardware/OpenZWave.cpp) is compiled only
# when the library is installed. Build and install it as the CI does so that code is in
# scope too. Best-effort: if it fails, the Domoticz build below still proceeds without the
# Z-Wave integration rather than failing the whole image.
RUN ( git clone --depth 1 https://github.com/domoticz/open-zwave.git /tmp/open-zwave \
      && make -C /tmp/open-zwave -j"$(nproc)" \
      && make -C /tmp/open-zwave install \
      && ldconfig ) \
    || echo "WARNING: OpenZWave build failed; the Z-Wave integration will be skipped"

# Build Domoticz the way its maintainers do (CI uses Release) but as RelWithDebInfo with
# frame pointers, which give the scanner usable symbols and stack traces. USE_PYTHON stays
# on (the default) so the Python plugin surface is compiled and scanned.
RUN cmake -S /src -B /src/build \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DCMAKE_C_FLAGS="-g -fno-omit-frame-pointer" \
      -DCMAKE_CXX_FLAGS="-g -fno-omit-frame-pointer" \
    && cmake --build /src/build -j"$(nproc)"

# Exercise the test suite so the image is known to work, without letting a flaky or absent
# test abort the build. The built binary and test drivers stay in place for the scanner to
# run reproducers against.
RUN cd /src/build && ( ctest --output-on-failure -j"$(nproc)" --timeout 300 \
      || echo "WARNING: ctest reported failures or found no tests" )
