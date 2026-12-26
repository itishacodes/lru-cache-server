FROM gcc:13 AS build
WORKDIR /app
COPY . .
RUN g++ -std=c++17 -O2 -pthread -static src/server.cpp -o server

FROM debian:bookworm-slim
COPY --from=build /app/server /usr/local/bin/server
USER nobody
EXPOSE 6380
ENTRYPOINT ["server", "--bind", "0.0.0.0"]
