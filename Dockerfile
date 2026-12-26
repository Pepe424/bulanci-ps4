# Development image: analysis, recompiler, Linux x86-64 build and PS4 cross-build.
FROM --platform=linux/amd64 ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
      bash ca-certificates curl wget git unzip tar xz-utils make cmake ninja-build pkg-config \
      clang-18 lld-18 llvm-18 libclang-rt-18-dev golang dotnet-sdk-8.0 \
      python3 python3-venv python3-pip python3-pil gdb file binutils \
      p7zip-full unar cabextract innoextract \
      libsdl2-dev xvfb xdotool imagemagick ffmpeg \
    && rm -rf /var/lib/apt/lists/*
RUN pip install --break-system-packages --no-cache-dir capstone==5.0.3 lief==0.15.1 pefile==2024.8.26 numpy unicorn==2.1.1
ENV DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_NOLOGO=1
WORKDIR /work
