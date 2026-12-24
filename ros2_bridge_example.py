import rclpy
from rclpy.node import Node
from sensor_msgs.msg import Imu
import yk_spatial

class YKSpatialBridgeNode(Node):
    def __init__(self):
        super().__init__('yk_spatial_telemetry_bridge')
        # FlatRegistry: flat-arena V2 engine (direct-mapped, zero-alloc ingest).
        # delta_t=0.01 -> 10 ms time bins; capacity=200000 events (12.2 MiB arena).
        # Note: payloads are truncated to 31 bytes by the fixed-size record.
        self.registry = yk_spatial.FlatRegistry(delta_t=0.01, capacity=200000)
        self.subscription = self.create_subscription(
            Imu,
            '/camera/imu',
            self.imu_callback,
            100
        )
        self.get_logger().info('YK-Spatial C++20 Telemetry Bridge initialized.')

    def imu_callback(self, msg: Imu):
        timestamp_sec = float(msg.header.stamp.sec) + (float(msg.header.stamp.nanosec) / 1e9)
        token_hash = 101
        modality_id = 1
        payload = f"AX:{msg.linear_acceleration.x:.2f},AY:{msg.linear_acceleration.y:.2f},AZ:{msg.linear_acceleration.z:.2f}"

        self.registry.insert(
            token_hash=token_hash,
            modality_id=modality_id,
            ts=timestamp_sec,
            payload_str=payload
        )

def main(args=None):
    rclpy.init(args=args)
    node = YKSpatialBridgeNode()
    try:
        rclpy.spin(node)
    except KeyboardInterrupt:
        pass
    finally:
        node.destroy_node()
        rclpy.shutdown()

if __name__ == '__main__':
    main()
