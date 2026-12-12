FROM ubuntu:24.04

RUN apt-get update && apt-get install -y sysbench fio python3

WORKDIR /bench

RUN dd if=/dev/zero of=/bench/base_layer.dat bs=1M count=100 status=none
