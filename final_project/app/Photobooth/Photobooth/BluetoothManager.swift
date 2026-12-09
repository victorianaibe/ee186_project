
import Foundation
import CoreBluetooth
import Combine
import UIKit

enum PhotoboothState {
    case idle
    case capturing
    case receiving
    case preview
    case printing
}

final class BluetoothManager: NSObject, ObservableObject,
                              CBCentralManagerDelegate, CBPeripheralDelegate {

    // Nordic UART Service UUIDs
    private let serviceUUID = CBUUID(string: "6E400001-B5A3-F393-E0A9-E50E24DCCA9E")
    private let rxUUID = CBUUID(string: "6E400002-B5A3-F393-E0A9-E50E24DCCA9E")
    private let txUUID = CBUUID(string: "6E400003-B5A3-F393-E0A9-E50E24DCCA9E")

    private var central: CBCentralManager!
    private var peripheral: CBPeripheral?
    private var rxCharacteristic: CBCharacteristic?
    private var buffer = Data()
    private var startTime: Date?
    private var timeoutTask: DispatchWorkItem?
    private var pendingCommand: String?

    // Variables accessible by SwiftUI
    @Published var state: PhotoboothState = .idle
    @Published var isConnected = false
    @Published var isReceiving = false
    @Published var status = "Initializing Bluetooth..."
    @Published var receivedBytes = 0
    @Published var elapsedTime = 0.0
    @Published var image: UIImage?

    let expectedSize = ImageDecoder.expectedSize

    var progress: Double {
        Double(receivedBytes) / Double(expectedSize)
    }

    override init() {
        super.init()
        central = CBCentralManager(delegate: self, queue: nil)
    }

    // MARK: - Bluetooth connection

    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        if central.state == .poweredOn {
            scan()
        } else {
            resetSession()
            isConnected = false
            status = "Bluetooth unavailable"
        }
    }

    func scan() {
        guard central.state == .poweredOn,
              peripheral == nil else { return }

        status = "Searching for Bluefruit..."
        central.scanForPeripherals(withServices: [serviceUUID])
    }

    func centralManager(
        _ central: CBCentralManager,
        didDiscover peripheral: CBPeripheral,
        advertisementData: [String: Any],
        rssi RSSI: NSNumber
    ) {
        guard self.peripheral == nil else { return }

        self.peripheral = peripheral
        central.stopScan()
        status = "Connecting..."
        central.connect(peripheral)
    }

    func centralManager(
        _ central: CBCentralManager,
        didConnect peripheral: CBPeripheral
    ) {
        peripheral.delegate = self
        status = "Discovering services..."
        peripheral.discoverServices([serviceUUID])
    }

    func centralManager(
        _ central: CBCentralManager,
        didFailToConnect peripheral: CBPeripheral,
        error: Error?
    ) {
        self.peripheral = nil
        status = "Connection failed"
    }

    func centralManager(
        _ central: CBCentralManager,
        didDisconnectPeripheral peripheral: CBPeripheral,
        error: Error?
    ) {
        resetSession()
        isConnected = false
        self.peripheral = nil
        rxCharacteristic = nil
        pendingCommand = nil
        status = "Disconnected"
    }

    // MARK: - Service and characteristic discovery

    func peripheral(
        _ peripheral: CBPeripheral,
        didDiscoverServices error: Error?
    ) {
        guard error == nil,
              let service = peripheral.services?.first(where: {
                  $0.uuid == serviceUUID
              }) else {
            status = "UART service not found"
            return
        }

        peripheral.discoverCharacteristics([rxUUID, txUUID], for: service)
    }

    func peripheral(
        _ peripheral: CBPeripheral,
        didDiscoverCharacteristicsFor service: CBService,
        error: Error?
    ) {
        guard error == nil,
              let characteristics = service.characteristics,
              let rx = characteristics.first(where: { $0.uuid == rxUUID }),
              let tx = characteristics.first(where: { $0.uuid == txUUID })
        else {
            status = "UART characteristics not found"
            return
        }

        rxCharacteristic = rx
        peripheral.setNotifyValue(true, for: tx)
    }

    func peripheral(
        _ peripheral: CBPeripheral,
        didUpdateNotificationStateFor characteristic: CBCharacteristic,
        error: Error?
    ) {
        guard characteristic.uuid == txUUID else { return }

        isConnected = error == nil && characteristic.isNotifying
        status = isConnected ? "Ready to capture" : "Subscription failed"
        state = .idle
    }

    // MARK: - Send commands

    @discardableResult
    private func sendCommand(_ command: String) -> Bool {
        guard isConnected,
              pendingCommand == nil,
              let peripheral,
              let rxCharacteristic else { return false }

        pendingCommand = command
        peripheral.writeValue(
            Data(command.utf8),
            for: rxCharacteristic,
            type: .withResponse
        )
        return true
    }

    func requestImage() {
        guard isConnected, !isReceiving,
              pendingCommand == nil, image == nil else { return }

        buffer.removeAll()
        receivedBytes = 0
        elapsedTime = 0
        isReceiving = true
        state = .receiving
        status = "Receiving image..."
        startTime = Date()

        guard sendCommand("I") else {
            failTransfer("Unable to request image")
            return
        }

        // Timeout if the image is incomplete
        timeoutTask?.cancel()

        let task = DispatchWorkItem { [weak self] in
            guard let self, self.isReceiving else { return }
            self.failTransfer("Image transfer timed out")
        }

        timeoutTask = task
        DispatchQueue.main.asyncAfter(
            deadline: .now() + 35,
            execute: task
        )
    }

    func approveImage() {
        guard state == .preview,
              image != nil, !isReceiving else { return }

        if sendCommand("P") {
            state = .printing
            status = "Printing photo..."
        }
    }

    func rejectImage() {
        guard state == .preview,
              image != nil, !isReceiving else { return }

        sendCommand("R")
    }

    func peripheral(
        _ peripheral: CBPeripheral,
        didWriteValueFor characteristic: CBCharacteristic,
        error: Error?
    ) {
        guard characteristic.uuid == rxUUID else { return }

        let command = pendingCommand
        pendingCommand = nil

        if let error {
            if command == "I" {
                failTransfer(error.localizedDescription)
            } else {
                status = "Command failed"

                if command == "P", state == .printing {
                    state = .preview
                }
            }
            return
        }

        if command == "P" {
            if state == .printing {
                status = "Printing photo..."
            }
        } else if command == "R" {
            resetSession()
            status = "Ready to capture"
        }
    }

    // MARK: - Receive status messages and image data

    func peripheral(
        _ peripheral: CBPeripheral,
        didUpdateValueFor characteristic: CBCharacteristic,
        error: Error?
    ) {
        guard characteristic.uuid == txUUID else { return }

        if let error {
            failTransfer(error.localizedDescription)
            return
        }

        guard let data = characteristic.value else { return }

        // Receive binary image data during an image transfer
        if isReceiving {
            buffer.append(data)
            receivedBytes = buffer.count

            if buffer.count > expectedSize {
                failTransfer("Unexpected payload size")
                return
            }

            if buffer.count == expectedSize {
                timeoutTask?.cancel()
                isReceiving = false
                elapsedTime = Date().timeIntervalSince(startTime ?? Date())

                image = ImageDecoder.decode(buffer)

                if image != nil {
                    state = .preview
                    status = "Photo ready!"
                } else {
                    failTransfer("Image decoding failed")
                    return
                }

                print("Received: \(receivedBytes) bytes")
                print("Elapsed time: \(elapsedTime) seconds")
            }

            return
        }

        // Otherwise, process STM32 status messages
        for byte in data {
            switch byte {

            case 0x43: // C - Camera capturing
                guard state == .idle || state == .capturing else { continue }
                image = nil
                receivedBytes = 0
                elapsedTime = 0
                state = .capturing
                status = "Camera capturing..."
                print("Camera capture started")

            case 0x56: // V - Preview ready
                guard state == .capturing || state == .idle else { continue }
                status = "Preview ready"
                print("Preview ready, requesting image")
                requestImage()

            case 0x44: // D - Printing done
                guard state == .printing else { continue }
                print("Printing completed")
                resetSession()
                status = "Ready to capture"

            case 0x45: // E - Camera or processing error
                if state == .capturing {
                    resetSession()
                    status = "Capture failed. Please try again."
                }

            default:
                print("Unknown status byte: \(byte)")
            }
        }
    }

    // MARK: - Reset session

    private func resetSession() {
        timeoutTask?.cancel()
        buffer.removeAll()
        image = nil
        isReceiving = false
        receivedBytes = 0
        elapsedTime = 0
        startTime = nil
        state = .idle
    }

    private func failTransfer(_ message: String) {
        resetSession()
        isConnected = false
        status = message

        // Reset connection before attempting another transfer
        if let peripheral {
            central.cancelPeripheralConnection(peripheral)
        }
    }
}
