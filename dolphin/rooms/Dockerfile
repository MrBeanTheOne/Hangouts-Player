# syntax=docker/dockerfile:1
# The patches that take a game to its room. From the repo root, with the results in this folder:
#   docker build -o dolphin/rooms dolphin/rooms
FROM devkitpro/devkitppc:20261102@sha256:04bab308c032848c1ca5a09c02b4aaa4d505efd7996aab05b9a4eb15231b2868 AS build
WORKDIR /src
# WiiLink's wfc-patcher-wii, at a fixed commit, with patcher.patch: our changes to it
ADD https://github.com/WiiLink24/wfc-patcher-wii.git#95834e9cba4241a39777b4ef0e8f44692939e4d7 .
COPY patcher.patch make.sh /
RUN git apply /patcher.patch && sh /make.sh RMCED00 RMCE01r0

FROM scratch
COPY --from=build /out/ /
