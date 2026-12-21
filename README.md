# NI gRPC Device Server and Client APIs

This repo contains the source code needed to build and run the NI gRPC Device Server for supported NI hardware driver APIs. Also contained in this repo are instructions and examples that demonstrate how to create client code that interacts with devices connected to an instance of the NI gRPC Device Server.

The server and the client APIs allow NI's instrumentation to be accessed and controlled through a remote interface via pre-defined APIs using a client/server architecture. The API is not a driver but instead a layer on top of the existing driver C APIs that provides remote capabilities.

For more detailed information on the server and API design refer to the [wiki](https://github.com/ni/grpc-device/wiki).

## Supported NI drivers
Indicates the most recent driver version used to test builds of the current source. Supported driver versions for specific releases will be found in the release notes for that version.

|NI Driver|Version Tested (Windows)|Version Tested (Linux) &nbsp;&nbsp;&nbsp;&nbsp;&nbsp;|Version Tested (Linux RT)|
| :------------------------ | :------------ | :------------ | :------------ |
| FPGA Interface            | 2024 Q2       | 2024 Q2       | 2024 Q2       |
| NI-DAQmx                  | 2026 Q4       | 2026 Q4       | 2026 Q4       |
| NI-DCPower                | 2023 Q1       | 2023 Q1       | 2023 Q1       |
| NI-Digital Pattern Driver | 2023 Q1       | Not Supported | Not Supported |
| NI-DMM                    | 2025 Q4       | 2025 Q4       | 2025 Q4       |
| NI-FGEN                   | 2023 Q1       | 2023 Q1       | 2023 Q1       |
| NI-RFmx Bluetooth         | 2027 Q1       | Not Supported | Not Supported |
| NI-RFmx BluetoothGen      | 2026 Q3       | Not Supported | Not Supported |
| NI-RFmx CDMA2k            | 2027 Q1       | Not Supported | Not Supported |
| NI-RFmx Demod             | 2027 Q1       | Not Supported | Not Supported |
| NI-RFmx EVDO              | 2027 Q1       | Not Supported | Not Supported |
| NI-RFmx GSM               | 2026 Q4       | Not Supported | Not Supported |
| NI-RFmx LTE               | 2026 Q4       | Not Supported | Not Supported |
| NI-RFmx OFDM              | 2026 Q4       | Not Supported | Not Supported |
| NI-RFmx Pulse             | 2026 Q3       | Not Supported | Not Supported |
| NI-RFmx NR                | 2027 Q1       | Not Supported | Not Supported |
| NI-RFmx SpecAn            | 2027 Q1       | Not Supported | Not Supported |
| NI-RFmx TD-SCDMA          | 2027 Q1       | Not Supported | Not Supported |
| NI-RFmx VNA               | 2026 Q4       | Not Supported | Not Supported |
| NI-RFmx WCDMA             | 2027 Q1       | Not Supported | Not Supported |
| NI-RFmx WLAN              | 2027 Q1       | Not Supported | Not Supported |
| NI-RFmx WLANGen           | 2026 Q2       | Not Supported | Not Supported |
| NI-RFSA                   | 2026 Q4       | 2026 Q4       | 2026 Q4       |
| NI-RFSG                   | 2026 Q4       | 2026 Q4       | 2026 Q4       |
| NI-SCOPE                  | 2023 Q2       | 2023 Q2       | 2023 Q2       |
| NI-SWITCH                 | 2023 Q1       | 2023 Q1       | 2023 Q1       |
| NI-TClk                   | 2023 Q1       | 2023 Q1       | 2023 Q1       |
| NI-VISA                   | 2024 Q1       | 2024 Q1       | 2024 Q1       |
| NI-XNET                   | 21.5.0        | 21.5.0        | 21.5.0        |

## Build Status
![Linux Build](https://github.com/ni/grpc-device/workflows/Build%20Matrix/badge.svg)
![NI Linux Real-Time Build](https://github.com/ni/grpc-device/workflows/NI%20Linux%20Real-Time%20Build/badge.svg)

## Downloading a Release

### Download the Server
1. (Windows Only) Download and install the latest [Microsoft Visual C++ Redistributable for Visual Studio 2022](https://support.microsoft.com/en-us/topic/the-latest-supported-visual-c-downloads-2647da03-1eea-4433-9aff-95f26a218cc0).
2. Navigate to the [Releases](https://github.com/ni/grpc-device/releases) page.
3. Download the latest Server Release `.tar.gz` or `.zip` for the desired platform.
4. Extract the contents of the `.tar.gz` or `.zip` to a directory with read and write permissions.
5. [Run the server](#running-the-grpc-server)
* **List of supported OS:**
  - Windows 64-bit
  - Linux 64-bit
  - NI Linux RT

### Download the Client Files
1. Navigate to the [Releases](https://github.com/ni/grpc-device/releases) page.
2. Download the latest Client Release's `ni-grpc-device-client.tar.gz` or `ni-grpc-device-client.zip` depending on the client platform.
3. Extract the contents of `ni-grpc-device-client.tar.gz` or `ni-grpc-device-client.zip` to a directory with read and write permissions.
4. [Create a gRPC client](#creating-a-grpc-client).

## Building Locally

If you're looking to build the grpc-device repo locally, look at the [Getting Started section of CONTRIBUTING.md](https://github.com/ni/grpc-device/blob/main/CONTRIBUTING.md#getting-started).

## Running the gRPC Server

The server's startup configuration is set by specifying port and security settings in a JSON configuration file. A default configuration file named `server_config.json` with an insecure configuration (no SSL/TLS) bound to localhost is located in the same directory as the server executable. For more information on SSL/TLS related security settings refer to the [SSL/TLS Support section](#ssltls-support). For more information on address binding refer to the [Bind Address Support section](#bind-address-support). The location of the server binary is not important as long as the user has proper permissions in the chosen directory.

There are two ways to start the server:

1. Launch the server application without specifying a path to a configuration file (use the default configuration file):

    **Windows**

    `.\ni_grpc_device_server.exe`

   **Note:** It is also possible to start the server by double-clicking the executable. Starting the server through a command prompt, however, allows for observation of [startup errors](#common-server-startup-errors).

    **Linux and Linux RT**

    `./ni_grpc_device_server`

2. Launch the server application by specifying a path (relative or absolute) to the configuration file:

    **Windows**

    `.\ni_grpc_device_server.exe C:\path\to\config\file\server_config.json`

    **Linux and Linux RT**

    `./ni_grpc_device_server /path/to/config/file/server_config.json`


If the server starts successfully on the port specified in the configuration file, then it will print a message to the terminal output:

```
Server listening on port 12345. Security is configured with insecure credentials.
```

**Note:** If port `0` is specified then the server will automatically select a port from the dynamic range. The port used will be reflected in the startup message.

If the server fails to start (i.e. a port is not specified in the configuration file) then an error message is printed in the terminal and the application will exit.

### Common Server Startup Errors

1. The datatypes of the values in the configuration file don't match the expected datatypes. For example, the port must be an integer type and not a string. The error message will provide specific details on the type requirements.
1. The configuration file can't be found at the provided location. This error can also occur if the user lacks read permissions for the file.
1. The server configuration file is malformed and is not in proper JSON format. Refer to the JSON configuration file in this readme for an example of the expected format.
1. The specified address is not valid. The solution is to select a valid IPv4 or IPv6 address.
1. The specified port is out of the allowed port range. The solution is to select a port in the allowable range (0-65535).
1. The specified port is already in use. The solution is to select another port or terminate the other application using the port.
1. Security configuration errors. See [Server Security Support wiki page](https://github.com/ni/grpc-device/wiki/Server-Security-Support).

### Default Configuration File (localhost):

Below are the contents of a default configuration file accepting localhost connections on port `31763` and configured without SSL/TLS.  A configuration file with these contents also exists in the same directory as the `ni_grpc_device_server` binary.

```json
{
    "address": "[::1]",
    "port": 31763,
    "security" : {
       "server_cert": "",
       "server_key": "",
       "root_cert": ""
    }
 }
```

### Bind Address Support

The server supports specifying the address to bind to in the JSON configuration file via the `"address"` field. The address can be used to enable local or remote connections. Address values include any valid IPv4 or IPv6 address.

| Address | Effect |
|---------|--------|
| `"[::1]"` or `"127.0.0.1"` | Bind to loopback only (local connections) |
| `"[::]"` or `"0.0.0.0"` | Bind to all interfaces (remote connections) |

**Default behavior by version:**

- **Versions < 2.18:** If no `"address"` field is specified, the server defaults to binding on all interfaces (`"[::]"`), allowing remote connections.
- **Versions >= 2.18:** If no `"address"` field is specified, the server defaults to binding on localhost only (`"[::1]"`). To allow remote connections, explicitly set `"address": "[::]"` in the configuration file.

Starting with version 2.18, the server logs a warning at startup if the bound address is a loopback address without TLS enabled, and also warns if binding to all interfaces without TLS. This helps ensure that remote-accessible deployments are configured securely.

Example configuration for remote access:
```json
{
   "port": 31763,
   "address": "[::]",
   "security": "..."
}
```

### Sideband Address Support

When moniker streaming with sideband support is enabled, the server also listens on a separate TCP port for sideband socket connections. The `"sideband_address"` and `"sideband_port"` fields set where it listens. The server also sends this address and port to clients in the `connection_url` field of `BeginSidebandStream` responses, so `"sideband_address"` must be an address that clients can reach.

| `"sideband_address"` | Effect |
|---------|--------|
| Not specified, `"localhost"`, or `"127.0.0.1"` | Listen on loopback only (local connections) |
| An IPv4 address or host name, for example `"192.168.1.10"` | Listen on that address only (remote connections to that address) |
| `"0.0.0.0"` | Listen on all interfaces |

`"sideband_port"` defaults to `50055`. The sideband listener is IPv4 only. `"[::1]"` and `"[::]"` are accepted and listen on loopback and all interfaces, respectively. Use an IPv4 address or host name, because the C++ sideband client cannot parse an IPv6 address in `connection_url`.

If the sideband listener cannot start (for example, the port is in use, `"sideband_address"` does not resolve, or it is an IPv6 address other than `"[::1]"` or `"[::]"`), the server prints an error but keeps running. `BeginSidebandStream` still succeeds, but clients cannot connect to the returned `connection_url`, and later `BeginSidebandStream` calls block until the server restarts.

**Default behavior by version:**

- **Versions < 2.21:** The sideband listener always listened on all interfaces, whatever `"sideband_address"` was set to. If no `"sideband_address"` field was specified, clients were still told to connect to `localhost`.
- **Versions >= 2.21:** The sideband listener listens only on the address in `"sideband_address"`, and defaults to loopback. To allow remote sideband clients, set `"sideband_address"` to an address of the server machine that clients can reach.

`"0.0.0.0"` makes the port reachable from other machines, but the server also sends that address to clients, and clients cannot connect to it. Use a specific address for remote clients.

Example configuration for remote sideband access:
```json
{
   "port": 31763,
   "address": "[::]",
   "sideband_address": "192.168.1.10",
   "sideband_port": 50055,
   "security": "..."
}
```

### Licensing behaviour

If you are using gRPC to control a licensed software, e.g. RFmx, the license checkout will happen on the machine running the gRPC server, not in the client side. As the license check-in happens, when the process which requested the license terminates, you need to close the gRPC server application to return the license. 

## Creating a gRPC Client

Each supported driver API has a corresponding `.proto` file that defines the interface used by clients to interact with the NI devices connected to the server. Creating a client requires compiling the `.proto` into supporting files in the client's language of choice using the protocol buffer compiler `protoc`. For more detailed information refer to the [Creating a gRPC Client wiki page](https://github.com/ni/grpc-device/wiki/Creating-a-gRPC-Client).

## SSL/TLS Support

The server supports both server-side TLS and mutual TLS. Security configuration is accomplished by setting the `server_cert`, `server_key` and `root_cert` values in the server's configuration file. The server expects the certificate files specified in the configuration file to exist in a `certs` folder that is located in the same directory as the configuration file being used by the server. For more detailed information on SSL/TLS support refer to the [Server Security Support wiki page](https://github.com/ni/grpc-device/wiki/Server-Security-Support).

### NI TLS Config Integration

Alternatively, when the `ni-tls-config` package is installed, the server can delegate TLS configuration by setting the top-level `"security"` field to `"ni-tls-config"` in `server_config.json`. The following snippet shows only the `ni-tls-config`-specific fields; keep other required fields (for example, `port`) in your configuration.

```json
{
   "security": "ni-tls-config",
   "feature_toggles": {
      "ni-tls-config": true
   }
}
```

When `ni-tls-config` is enabled, certificate and trust settings are read from the `ni-tls-config` YAML file instead of `server_config.json` certificate fields.

With this setting the server reads TLS configuration at startup from the per-service YAML file managed by `ni-tls-config` (`ni-grpc-device.conf.yml`). A template for this file is distributed alongside the server binary. Place it in the location expected by `ni-tls-config`:

- **Windows**: `C:\ProgramData\National Instruments\nitlsconfig\server.d\ni-grpc-device.conf.yml`
- **Linux**: `/etc/nitlsconfig/server.d/ni-grpc-device.conf.yml`

If `"security": "ni-tls-config"` is configured but the `ni-tls-config` library is not installed, the server logs an error and exits instead of starting insecurely.

Once `ni-tls-config` is enabled, use NI Hardware Configuration Utility on each client machine to configure the desired security settings.

### Audit Logging

The server logs audit messages to the Windows Event Log and Linux Syslog. On Windows, events are logged from the `ni-grpc-device-server` source. These events will be automatically placed under the default Application log (seen under the Windows folder in the Event Viewer app). It is recommended to add the following registry key to properly register it as a source:

`HKEY_LOCAL_MACHINE\SYSTEM\CurrentControlSet\Services\EventLog\National Instruments\ni-grpc-device-server`

Then add the following values:
  - `EventMessageFile (REG_EXPAND_SZ): %systemroot%\System32\mscoree.dll`
  - `TypesSupported (REG_DWORD): 7`

This recommendation is taken directly from [spdlog's documentation](https://github.com/gabime/spdlog/blob/v1.x/include/spdlog/sinks/win_eventlog_sink.h).

NI's official installer for `grpc-device` automatically sets this registry key. This installer is included with installations of InstrumentStudio, several MI drivers, and more.
