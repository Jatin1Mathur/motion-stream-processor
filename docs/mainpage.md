# Motion Stream Processor - C++ API

C++17 pipeline: IMU batches arrive as Protobuf over MQTT, are processed by a sharded
worker pool and stored in PostgreSQL. Start with these classes:

| Class | Role |
|---|---|
| msp::Pipeline | sharded worker pool and batching writer |
| msp::BoundedQueue | thread-safe bounded queue with close() for shutdown |
| msp::Windower | per-device sliding windows, duplicate and gap handling |
| msp::FeatureExtractor | motion features: step detection, DFT, SMA, orientation |
| msp::PostgresStorage | COPY into a staging table + idempotent insert |
| msp::MqttSubscriber | RAII wrapper around libmosquitto |

The project README and the learning guide (LEARNING.md) are in the repository root.
