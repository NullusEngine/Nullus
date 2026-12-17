import type { ComponentHandshake, ProtocolVersion } from './contracts.generated.js';
import { ControlFailure } from './errors.js';

export const COMPONENT_VERSION = '0.4.0';
export const NODE_VERSION = '24.14.1';
export const PROTOCOL: ProtocolVersion = Object.freeze({ major: 2, minor: 0 });
export const MCP_PROTOCOL = '2025-11-25';
export const BOOTSTRAP_READER = '00000000-0000-4000-8000-000000000001';
export function handshake(component: ComponentHandshake['component']): ComponentHandshake {
  return { schemaVersion: 1, component, componentVersion: COMPONENT_VERSION, protocol: PROTOCOL, schemaVersions: [2, 1] };
}
export function assertProtocol(version: ProtocolVersion): void {
  if (version.major !== PROTOCOL.major || version.minor !== PROTOCOL.minor)
    throw new ControlFailure('ProtocolIncompatible', 'This release requires Control protocol 2.0.');
}
export function assertComponent(component: ComponentHandshake): void {
  assertProtocol(component.protocol);
  if (component.componentVersion !== COMPONENT_VERSION || !component.schemaVersions.includes(2))
    throw new ControlFailure('ComponentIncompatible', 'This release requires component 0.4.0 and contract schema 2.');
  if (!['mcp-adapter', 'test-client', 'enrollment-client', 'control-console','editor-bridge'].includes(component.component))
    throw new ControlFailure('PermissionDenied', 'This component is not enabled.');
}
export function assertNodeVersion(): void {
  if (process.versions.node !== NODE_VERSION)
    throw new ControlFailure('ComponentIncompatible', `Node.js ${NODE_VERSION} is required; found ${process.versions.node}.`);
}
