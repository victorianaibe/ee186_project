import UIKit

struct ImageDecoder {
    static let width = 240
    static let height = 180
    static let bits = 4
    static let expectedSize = width * height * bits / 8

    static func decode(_ data: Data) -> UIImage? {
        guard data.count == expectedSize else {
            return nil
        }

        var pixels = [UInt8](repeating: 0, count: width * height)

        // Unpack two 4-bit pixels from each byte
        for (i, byte) in data.enumerated() {
            pixels[2 * i] = (byte >> 4) * 17
            pixels[2 * i + 1] = (byte & 0x0F) * 17
        }

        // Create grayscale image
        let colorSpace = CGColorSpaceCreateDeviceGray()

        guard let provider = CGDataProvider(data: Data(pixels) as CFData),
              let image = CGImage(
                width: width,
                height: height,
                bitsPerComponent: 8,
                bitsPerPixel: 8,
                bytesPerRow: width,
                space: colorSpace,
                bitmapInfo: CGBitmapInfo(rawValue: 0),
                provider: provider,
                decode: nil,
                shouldInterpolate: false,
                intent: .defaultIntent
              ) else {
            return nil
        }

        return UIImage(cgImage: image)
    }
}