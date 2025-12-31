#!/usr/bin/env python3
"""
Generate FMI 3.0 modelDescription.xml from Zephyr DTS

This script parses the preprocessed Zephyr device tree (zephyr.dts) to find
all ZIL driver instances and generates a complete FMI 3.0 modelDescription.xml
file with all variables automatically defined.

Usage:
    python3 gen_model_description.py --dts build/zephyr/zephyr.dts --output modelDescription.xml
"""

import argparse
import re
import sys
from dataclasses import dataclass
from typing import List, Dict, Optional
from xml.etree import ElementTree as ET
from xml.dom import minidom


@dataclass
class ZilVariable:
    """Represents a single FMI variable from a ZIL driver"""
    name: str
    value_reference: int
    variable_type: str  # "Boolean", "Float64", "Int32", etc.
    causality: str  # "input", "output", "parameter", etc.
    variability: str  # "discrete", "continuous", "tunable"
    description: str
    unit: Optional[str] = None
    min_value: Optional[float] = None
    max_value: Optional[float] = None
    start_value: Optional[str] = None


@dataclass
class ZilDriver:
    """Represents a ZIL driver instance from DTS"""
    node_name: str
    compatible: str
    base_variable_id: int
    num_units: int
    properties: Dict[str, any]


class DTSParser:
    """Parse preprocessed Zephyr DTS to find ZIL driver nodes"""
    
    # Map of compatible strings to driver info
    ZIL_DRIVERS = {
        'zephyr,gpio-zil': {
            'type': 'Boolean',
            'causality': 'output',
            'variability': 'discrete',
            'unit': None,
            'count_property': 'ngpios',
            'name_format': '{node}_pin{idx}',
            'description': 'GPIO pin {idx}',
            'start': 'false'
        },
        'zephyr,adc-zil': {
            'type': 'Float64',
            'causality': 'parameter',  # Changed from 'input' - parameters can be continuous
            'variability': 'tunable',   # Changed from 'continuous' - tunable means settable during simulation
            'unit': None,               # Removed 'mV' - not in standard unit definitions
            'count_property': 'nchannels',
            'name_format': '{node}_ch{idx}_mv',
            'description': 'ADC channel {idx} voltage in millivolts',
            'start': '0.0'
        },
        'zephyr,pwm-zil': {
            'type': 'UInt32',
            'causality': 'output',
            'variability': 'discrete',
            'unit': None,
            'count_property': 'num-channels',
            'name_format': '{node}_ch{idx}_duty',
            'description': 'PWM channel {idx} duty cycle',
            'start': '0'
        },
    }
    
    def __init__(self, dts_path: str):
        self.dts_path = dts_path
        self.drivers: List[ZilDriver] = []
    
    def parse(self) -> List[ZilDriver]:
        """Parse DTS file and extract ZIL drivers"""
        with open(self.dts_path, 'r') as f:
            content = f.read()
        
        # Find all ZIL driver nodes
        for compat, driver_info in self.ZIL_DRIVERS.items():
            # Find nodes with this compatible string
            node_pattern = r'(\w+):\s+(\w+)\s*\{(.*?)\};'
            matches = re.finditer(node_pattern, content, re.MULTILINE | re.DOTALL)
            
            for match in matches:
                node_content = match.group(3)
                
                # Check if this node matches our compatible string
                if f'compatible = "{compat}"' not in node_content:
                    continue
                
                driver = self._extract_driver_from_node(
                    match.group(1),  # node_label
                    match.group(2),  # node_name  
                    node_content,
                    compat,
                    driver_info
                )
                if driver:
                    self.drivers.append(driver)
        
        return self.drivers
    
    def _extract_driver_from_node(self, node_label: str, node_name: str, 
                                   node_content: str, compatible: str,
                                   driver_info: dict) -> Optional[ZilDriver]:
        """Extract driver information from node content"""
        try:
            # Extract base-variable-id
            base_var_match = re.search(r'base-variable-id\s*=\s*<\s*0x([0-9a-fA-F]+)\s*>', node_content)
            if not base_var_match:
                return None
            base_var_id = int(base_var_match.group(1), 16)
            
            # Extract count property
            count_prop = driver_info['count_property']
            count_match = re.search(
                count_prop.replace('-', r'\-') + r'\s*=\s*<\s*0x([0-9a-fA-F]+)\s*>',
                node_content
            )
            if not count_match:
                return None
            num_units = int(count_match.group(1), 16)
            
            # Extract additional properties if present
            properties = {
                'node_label': node_label,
            }
            
            # For ADC, try to extract voltage reference info
            if compatible == 'zephyr,adc-zil':
                ref_match = re.search(r'ref-vdd-mv\s*=\s*<\s*0x([0-9a-fA-F]+)\s*>', node_content)
                if ref_match:
                    properties['ref_vdd_mv'] = int(ref_match.group(1), 16)
            
            return ZilDriver(
                node_name=node_label,
                compatible=compatible,
                base_variable_id=base_var_id,
                num_units=num_units,
                properties=properties
            )
        except (IndexError, ValueError) as e:
            print(f"Warning: Failed to parse driver node {node_label}: {e}", file=sys.stderr)
            return None


class ModelDescriptionGenerator:
    """Generate FMI 3.0 modelDescription.xml"""
    
    def __init__(self, drivers: List[ZilDriver]):
        self.drivers = drivers
        self.variables: List[ZilVariable] = []
    
    def generate_variables(self):
        """Generate FMI variables from ZIL drivers"""
        # Add time variable (required by FMI 3.0)
        self.variables.append(ZilVariable(
            name="time",
            value_reference=0,
            variable_type="Float64",
            causality="independent",
            variability="continuous",
            description="Simulation time in seconds"
        ))
        
        # Generate variables for each driver
        for driver in self.drivers:
            driver_info = DTSParser.ZIL_DRIVERS.get(driver.compatible)
            if not driver_info:
                continue
            
            for idx in range(driver.num_units):
                var_name = driver_info['name_format'].format(
                    node=driver.node_name,
                    idx=idx
                )
                var_ref = driver.base_variable_id + idx
                
                description = driver_info['description'].format(idx=idx)
                
                # For ADC, set max value based on ref voltage
                max_val = None
                if driver.compatible == 'zephyr,adc-zil':
                    max_val = driver.properties.get('ref_vdd_mv', 3300)
                
                var = ZilVariable(
                    name=var_name,
                    value_reference=var_ref,
                    variable_type=driver_info['type'],
                    causality=driver_info['causality'],
                    variability=driver_info['variability'],
                    description=description,
                    unit=driver_info['unit'],
                    min_value=0.0 if max_val else None,
                    max_value=float(max_val) if max_val else None,
                    start_value=driver_info.get('start')
                )
                self.variables.append(var)
    
    def generate_xml(self, output_path: str):
        """Generate modelDescription.xml file"""
        # Create root element
        root = ET.Element('fmiModelDescription')
        root.set('fmiVersion', '3.0')
        root.set('modelName', 'ZephyrFMU')
        root.set('instantiationToken', '{8c4e810f-3df3-4a00-8276-176fa3c9f9e0}')
        root.set('description', 'FMU for Zephyr native_sim co-simulation via ZeroMQ')
        root.set('version', '1.0')
        root.set('generationTool', 'gen_model_description.py')
        root.set('generationDateAndTime', '2025-12-13T00:00:00Z')
        
        # CoSimulation element
        cosim = ET.SubElement(root, 'CoSimulation')
        cosim.set('modelIdentifier', 'ZephyrFMU')
        cosim.set('hasEventModel', 'false')
        cosim.set('needsExecutionTool', 'false')
        cosim.set('canBeInstantiatedOnlyOncePerProcess', 'false')
        cosim.set('canGetAndSetFMUState', 'false')
        cosim.set('canSerializeFMUState', 'false')
        cosim.set('providesDirectionalDerivatives', 'false')
        cosim.set('providesAdjointDerivatives', 'false')
        cosim.set('providesPerElementDependencies', 'false')
        
        # LogCategories
        log_cats = ET.SubElement(root, 'LogCategories')
        for cat_name, cat_desc in [
            ('logAll', 'Log all messages'),
            ('logError', 'Log error messages'),
            ('logFmiCall', 'Log FMI function calls'),
            ('logEvent', 'Log event-related messages')
        ]:
            cat = ET.SubElement(log_cats, 'Category')
            cat.set('name', cat_name)
            cat.set('description', cat_desc)
        
        # DefaultExperiment
        exp = ET.SubElement(root, 'DefaultExperiment')
        exp.set('startTime', '0.0')
        exp.set('stopTime', '10.0')
        exp.set('stepSize', '0.01')
        
        # ModelVariables
        model_vars = ET.SubElement(root, 'ModelVariables')
        
        for var in self.variables:
            var_elem = ET.SubElement(model_vars, var.variable_type)
            var_elem.set('name', var.name)
            var_elem.set('valueReference', str(var.value_reference))
            var_elem.set('causality', var.causality)
            var_elem.set('variability', var.variability)
            
            # Set initial attribute based on causality
            if var.causality == 'independent':
                # Independent variables (time) don't have initial
                pass
            elif var.causality in ['parameter', 'input']:
                var_elem.set('initial', 'exact')
            elif var.causality == 'output':
                var_elem.set('initial', 'calculated')
            
            if var.description:
                var_elem.set('description', var.description)
            
            # Add start value only for initial="exact" (parameters/inputs)
            # FMI 3.0 rule: initial="calculated" cannot have start values
            if var.start_value is not None and var.causality in ['parameter', 'input']:
                var_elem.set('start', var.start_value)
            
            if var.unit:
                var_elem.set('unit', var.unit)
            
            if var.min_value is not None:
                var_elem.set('min', str(var.min_value))
            
            if var.max_value is not None:
                var_elem.set('max', str(var.max_value))
        
        # ModelStructure
        model_struct = ET.SubElement(root, 'ModelStructure')
        
        # Add outputs
        for var in self.variables:
            if var.causality == 'output':
                output = ET.SubElement(model_struct, 'Output')
                output.set('valueReference', str(var.value_reference))
        
        # Pretty print and write
        xml_str = minidom.parseString(ET.tostring(root)).toprettyxml(indent='    ')
        
        # Remove extra blank lines
        lines = [line for line in xml_str.split('\n') if line.strip()]
        xml_str = '\n'.join(lines)
        
        with open(output_path, 'w') as f:
            f.write(xml_str)
        
        print(f"Generated {output_path} with {len(self.variables)} variables")
        print(f"  - Drivers found: {len(self.drivers)}")
        for driver in self.drivers:
            print(f"    - {driver.node_name}: {driver.compatible} "
                  f"({driver.num_units} units, var_id {driver.base_variable_id}-"
                  f"{driver.base_variable_id + driver.num_units - 1})")


def main():
    parser = argparse.ArgumentParser(
        description='Generate FMI 3.0 modelDescription.xml from Zephyr DTS'
    )
    parser.add_argument(
        '--dts',
        required=True,
        help='Path to preprocessed zephyr.dts file (e.g., build/zephyr/zephyr.dts)'
    )
    parser.add_argument(
        '--output',
        required=True,
        help='Output path for modelDescription.xml'
    )
    
    args = parser.parse_args()
    
    # Parse DTS
    print(f"Parsing DTS: {args.dts}")
    dts_parser = DTSParser(args.dts)
    drivers = dts_parser.parse()
    
    if not drivers:
        print("Warning: No ZIL drivers found in DTS", file=sys.stderr)
        return 1
    
    # Generate model description
    print(f"Generating model description...")
    generator = ModelDescriptionGenerator(drivers)
    generator.generate_variables()
    generator.generate_xml(args.output)
    
    print(f"\nSuccess! Generated {args.output}")
    return 0


if __name__ == '__main__':
    sys.exit(main())
